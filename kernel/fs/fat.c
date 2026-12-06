/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "fat.h"

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static bool rd(struct fat_fs *fs, uint32_t lba, uint8_t *sec)
{
	if (lba >= fs->dev->sectors)
		return false;
	return blk_read(fs->dev, lba, 1, sec);
}

/* n bytes of the FAT starting at a byte offset, which may straddle a sector boundary. */
static bool fat_bytes(struct fat_fs *fs, uint32_t off, uint8_t *out, unsigned n)
{
	uint8_t sec[BLK_SECTOR];
	while (n) {
		uint32_t lba = fs->fat_lba + off / fs->bps;
		unsigned at = off % fs->bps;
		unsigned take = fs->bps - at;
		if (take > n)
			take = n;
		if (!rd(fs, lba, sec))
			return false;
		memcpy(out, sec + at, take);
		out += take;
		off += take;
		n -= take;
	}
	return true;
}

uint32_t fat_chain_next(struct fat_fs *fs, uint32_t c)
{
	uint8_t b[4];
	uint32_t v;

	if (c < 2 || c > fs->clusters + 1)
		return 0;
	if (fs->bits == 12) {
		uint32_t off = c + c / 2;
		if (!fat_bytes(fs, off, b, 2))
			return 0;
		uint32_t w = (uint32_t)(b[0] | (b[1] << 8));
		v = (c & 1) ? (w >> 4) : (w & 0x0FFF);
		if (v >= 0x0FF8)
			return 0;
	} else if (fs->bits == 16) {
		if (!fat_bytes(fs, c * 2, b, 2))
			return 0;
		v = (uint32_t)(b[0] | (b[1] << 8));
		if (v >= 0xFFF8)
			return 0;
	} else {
		if (!fat_bytes(fs, c * 4, b, 4))
			return 0;
		v = le32(b) & 0x0FFFFFFFu;
		if (v >= 0x0FFFFFF8u)
			return 0;
	}
	/* 0 is a free cluster and 1 is reserved: neither is a link in a chain. */
	if (v < 2)
		return 0;
	if (v > fs->clusters + 1)
		return 0;
	return v;
}

bool fat_probe(struct block_dev *d, struct fat_fs *fs)
{
	uint8_t sec[BLK_SECTOR];
	if (!d || !fs)
		return false;
	memset(fs, 0, sizeof *fs);
	if (!blk_read(d, 0, 1, sec))
		return false;
	if (sec[510] != 0x55 || sec[511] != 0xAA)
		return false;
	fs->dev = d;
	fs->bps = le16(sec + 11);
	fs->spc = sec[13];
	fs->reserved = le16(sec + 14);
	fs->nfats = sec[16];
	fs->root_ents = le16(sec + 17);
	uint32_t tot16 = le16(sec + 19);
	uint32_t tot32 = le32(sec + 32);
	fs->total_sectors = tot16 ? tot16 : tot32;
	uint32_t fatsz16 = le16(sec + 22);
	uint32_t fatsz32 = le32(sec + 36);
	fs->root_cluster = le32(sec + 44);

	/* Only the sector size every volume on a PC uses. A 1024 or 4096 byte sector volume is a
	 * refusal with a reason, not a guess. */
	if (fs->bps != BLK_SECTOR)
		return false;
	if (!fs->spc || (fs->spc & (fs->spc - 1)) || fs->spc > 64)
		return false;
	if (!fs->reserved || !fs->nfats || fs->nfats > 2)
		return false;
	if (!fs->total_sectors || fs->total_sectors > d->sectors)
		return false;
	fs->fatsz = fatsz16 ? fatsz16 : fatsz32;
	if (!fs->fatsz)
		return false;
	fs->fat_lba = fs->reserved;
	fs->root_lba = fs->reserved + fs->nfats * fs->fatsz;
	fs->data_lba = fs->root_lba + (fs->root_ents * 32) / fs->bps;
	if (fs->data_lba >= fs->total_sectors)
		return false;
	fs->clusters = (fs->total_sectors - fs->data_lba) / fs->spc;
	if (fs->clusters < 1)
		return false;
	if (fatsz16 == 0)
		fs->bits = 32;
	else if (fs->clusters < 4085)
		fs->bits = 12;
	else if (fs->clusters < 65525)
		fs->bits = 16;
	else
		fs->bits = 32;
	if (fs->bits == 32 && fs->root_ents != 0)
		return false;			/* a FAT32 volume has no fixed root */
	return true;
}

/* The 8.3 checksum a long-name entry carries, so a name that does not belong to the entry after it
 * is not used. */
static uint8_t sfn_sum(const uint8_t *e)
{
	uint8_t s = 0;
	for (unsigned i = 0; i < 11; i++)
		s = (uint8_t)(((s & 1) ? 0x80 : 0) + (s >> 1) + e[i]);
	return s;
}

struct dir_walk {
	struct fat_dirent *out;
	unsigned max;
	unsigned n;
	const char *want;
	struct fat_dirent found;
	bool hit;
	char lfn[FAT_NAME_MAX];
	unsigned lfn_len;
	uint8_t lfn_sum;
	bool lfn_ok;
};

static void put_lfn_chunk(struct dir_walk *w, const uint8_t *e)
{
	/* Thirteen UTF-16 characters, three pieces, in the order they appear in the entry. */
	static const unsigned off[3] = { 1, 14, 28 };
	static const unsigned len[3] = { 10, 12, 4 };
	/* The entries arrive last chunk first, so a chunk is written at its own place in the name:
	 * ordinal 1 holds the first thirteen characters. */
	unsigned ordinal = e[0] & 0x1F;
	unsigned base = (ordinal - 1) * 13;
	for (unsigned k = 0; k < 3; k++) {
		for (unsigned i = 0; i < len[k]; i += 2) {
			unsigned ch = (unsigned)e[off[k] + i] | ((unsigned)e[off[k] + i + 1] << 8);
			unsigned at = base + (off[k] == 1 ? i / 2 : (off[k] == 14 ? 5 + i / 2 : 11 + i / 2));
			if (ch == 0 || ch == 0xFFFF)
				continue;
			/* Names longer than the buffer are truncated, never overrun. */
			if (at + 1 < FAT_NAME_MAX) {
				w->lfn[at] = (char)ch;	/* ASCII is what a test volume holds */
				if (at + 1 > w->lfn_len)
					w->lfn_len = at + 1;
			}
		}
	}
	w->lfn_sum = e[13];
	w->lfn_ok = true;
}

static void entry_name(const uint8_t *e, char *out, unsigned max)
{
	unsigned n = 0;
	for (unsigned i = 0; i < 8 && n + 1 < max; i++) {
		if (e[i] == ' ')
			break;
		out[n++] = (char)e[i];
	}
	bool dot = false;
	for (unsigned i = 8; i < 11; i++)
		if (e[i] != ' ')
			dot = true;
	if (dot && n + 1 < max) {
		out[n++] = '.';
		for (unsigned i = 8; i < 11 && n + 1 < max; i++) {
			if (e[i] == ' ')
				break;
			out[n++] = (char)e[i];
		}
	}
	out[n] = 0;
}

static bool ci_equal(const char *a, const char *b)
{
	for (;; a++, b++) {
		char x = *a, y = *b;
		if (x >= 'a' && x <= 'z')
			x = (char)(x - 'a' + 'A');
		if (y >= 'a' && y <= 'z')
			y = (char)(y - 'a' + 'A');
		if (x != y)
			return false;
		if (!x)
			return true;
	}
}

static void take_entry(struct dir_walk *w, const struct fat_fs *fs, const uint8_t *e)
{
	uint8_t attr = e[11];
	if (e[0] == 0xE5)
		return;					/* deleted */
	if (attr == 0x0F) {
		put_lfn_chunk(w, e);
		return;
	}
	if (attr & 0x08)
		return;					/* volume label */
	char name[FAT_NAME_MAX];
	entry_name(e, name, sizeof name);
	/* The NT case flags: a name kept in upper case that the volume says is lower case. */
	if (e[12] & 0x18) {
		bool ext = false;
		for (unsigned i = 0; name[i]; i++) {
			if (name[i] == '.')
				ext = true;
			bool lower = ext ? (e[12] & 0x10) != 0 : (e[12] & 0x08) != 0;
			if (lower && name[i] >= 'A' && name[i] <= 'Z')
				name[i] = (char)(name[i] - 'A' + 'a');
		}
	}
	if (!strcmp(name, ".") || !strcmp(name, "..")) {
		w->lfn_len = 0;
		w->lfn_ok = false;
		return;
	}
	bool use_lfn = w->lfn_ok && w->lfn_sum == sfn_sum(e) && w->lfn_len > 0;
	unsigned llen = w->lfn_len;
	w->lfn_len = 0;
	w->lfn_ok = false;

	struct fat_dirent d;
	memset(&d, 0, sizeof d);
	if (use_lfn) {
		unsigned i = 0;
		for (; i < llen && i + 1 < FAT_NAME_MAX; i++)
			d.name[i] = w->lfn[i];
		d.name[i] = 0;
	} else {
		{ unsigned k = 0; for (; name[k] && k + 1 < FAT_NAME_MAX; k++) d.name[k] = name[k]; d.name[k] = 0; }
	}
	d.attr = attr;
	d.size = le32(e + 28);
	/* FAT32 keeps the high half of the first cluster in the entry's other field. */
	d.first = le16(e + 26);
	if (fs->bits == 32)
		d.first |= (uint32_t)le16(e + 20) << 16;
	d.dir = (attr & 0x10) != 0;

	if (w->want) {
		if (ci_equal(d.name, w->want) || ci_equal(name, w->want)) {
			w->found = d;
			w->hit = true;
		}
		return;
	}
	if (w->n < w->max)
		w->out[w->n] = d;
	w->n++;
}

/* Walk one directory: the fixed root of a FAT12/16 volume, or a cluster chain. */
static bool walk_dir(struct fat_fs *fs, uint32_t cluster, struct dir_walk *w)
{
	uint8_t sec[BLK_SECTOR];

	if (fs->bits != 32 && cluster == 0) {
		for (uint32_t s = 0; s < (uint32_t)fs->root_ents * 32 / fs->bps; s++) {
			if (!rd(fs, fs->root_lba + s, sec))
				return false;
			for (unsigned o = 0; o + 32 <= fs->bps; o += 32) {
				if (sec[o] == 0x00)
					return true;
				take_entry(w, fs, sec + o);
			}
		}
		return true;
	}
	uint32_t c = cluster ? cluster : fs->root_cluster;
	unsigned guard = fs->clusters + 2;
	while (c >= 2 && guard--) {
		for (uint32_t s = 0; s < fs->spc; s++) {
			uint32_t lba = fs->data_lba + (c - 2) * fs->spc + s;
			if (!rd(fs, lba, sec))
				return false;
			for (unsigned o = 0; o + 32 <= fs->bps; o += 32) {
				if (sec[o] == 0x00)
					return true;
				take_entry(w, fs, sec + o);
			}
		}
		c = fat_chain_next(fs, c);
	}
	return true;
}

int fat_list(struct fat_fs *fs, uint32_t dir_cluster, struct fat_dirent *out, unsigned max)
{
	if (!fs || !out)
		return -1;
	struct dir_walk w;
	memset(&w, 0, sizeof w);
	w.out = out;
	w.max = max;
	if (!walk_dir(fs, dir_cluster, &w))
		return -1;
	return (int)(w.n < max ? w.n : max);
}

int fat_find(struct fat_fs *fs, uint32_t dir_cluster, const char *name, struct fat_dirent *out)
{
	if (!fs || !name || !out)
		return -1;
	struct dir_walk w;
	memset(&w, 0, sizeof w);
	w.want = name;
	if (!walk_dir(fs, dir_cluster, &w))
		return -1;
	if (!w.hit)
		return 0;
	*out = w.found;
	return 1;
}

int fat_read_file(struct fat_fs *fs, const struct fat_dirent *e, void *buf, unsigned max)
{
	if (!fs || !e || (!buf && max))
		return -1;
	if (e->dir)
		return -1;
	uint8_t *dst = buf;
	unsigned done = 0;
	uint32_t c = e->first;
	unsigned guard = fs->clusters + 2;
	uint8_t sec[BLK_SECTOR];
	while (c >= 2 && done < e->size && done < max && guard--) {
		for (uint32_t s = 0; s < fs->spc && done < e->size && done < max; s++) {
			uint32_t lba = fs->data_lba + (c - 2) * fs->spc + s;
			if (!rd(fs, lba, sec))
				return -1;
			unsigned take = fs->bps;
			if (take > e->size - done)
				take = e->size - done;
			if (take > max - done)
				take = max - done;
			memcpy(dst + done, sec, take);
			done += take;
		}
		c = fat_chain_next(fs, c);
	}
	return (int)done;
}

static void put_str(char *out, unsigned max, unsigned *n, const char *s)
{
	while (s && *s && *n + 1 < max)
		out[(*n)++] = *s++;
}

static void put_num(char *out, unsigned max, unsigned *n, unsigned v)
{
	char num[12];
	unsigned d = 0;
	if (!v)
		num[d++] = '0';
	while (v && d < sizeof num) {
		num[d++] = (char)('0' + (char)(v % 10));
		v /= 10;
	}
	while (d && *n + 1 < max)
		out[(*n)++] = num[--d];
}

void fat_describe(const struct fat_fs *fs, char *out, unsigned max)
{
	if (!out || !max)
		return;
	unsigned n = 0;
	put_str(out, max, &n, "FAT");
	put_num(out, max, &n, fs->bits);
	put_str(out, max, &n, ", ");
	put_num(out, max, &n, (unsigned)(fs->bps * fs->spc));
	put_str(out, max, &n, " bytes per cluster, ");
	put_num(out, max, &n, (unsigned)fs->clusters);
	put_str(out, max, &n, " clusters, ");
	put_num(out, max, &n, fs->nfats);
	put_str(out, max, &n, fs->nfats == 1 ? " FAT" : " FATs");
	out[n] = 0;
}

int fat_read_at(struct fat_fs *fs, uint32_t first, uint32_t size, uint32_t off, void *buf,
		unsigned len)
{
	if (!fs || (!buf && len))
		return -1;
	if (off >= size)
		return 0;
	if (len > size - off)
		len = size - off;
	uint32_t per = (uint32_t)fs->bps * fs->spc;
	uint32_t skip = off / per;
	uint32_t within = off % per;
	uint32_t c = first;
	unsigned guard = fs->clusters + 2;
	while (skip-- && c >= 2 && guard--)
		c = fat_chain_next(fs, c);
	if (c < 2)
		return -1;
	uint8_t *dst = buf;
	unsigned done = 0;
	uint8_t sec[BLK_SECTOR];
	while (done < len && c >= 2 && guard--) {
		for (uint32_t s = 0; s < fs->spc && done < len; s++) {
			uint32_t lba = fs->data_lba + (c - 2) * fs->spc + s;
			if (!rd(fs, lba, sec))
				return -1;
			unsigned at = (s + 1) * fs->bps <= within ? fs->bps : 0;
			if (within >= (s + 1) * fs->bps)
				continue;
			unsigned from = within > s * fs->bps ? within - s * fs->bps : 0;
			unsigned take = fs->bps - from;
			if (take > len - done)
				take = len - done;
			memcpy(dst + done, sec + from, take);
			done += take;
			(void)at;
		}
		within = 0;
		c = fat_chain_next(fs, c);
	}
	return (int)done;
}
