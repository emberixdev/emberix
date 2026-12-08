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
	/* FAT32 keeps a free-cluster count and a next-free hint in a sector of its own. It is a hint,
	 * not the truth - the FAT is the truth - but a writer that never updates it leaves a volume
	 * every other tool complains about. */
	fs->fsinfo_lba = 0;
	if (fs->bits == 32) {
		uint8_t bs[BLK_SECTOR], fsi[BLK_SECTOR];
		uint32_t lba = 0;
		if (rd(fs, 0, bs))
			lba = le16(bs + 48);
		if (lba && lba < fs->total_sectors && rd(fs, lba, fsi) &&
		    le32(fsi) == 0x41615252u && le32(fsi + 484) == 0x61417272u)
			fs->fsinfo_lba = lba;
	}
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

/* ---------------- writing ----------------
 *
 * The volume is written through the same block layer that reads it, and every sector is read
 * before it is changed: a directory entry is 32 bytes inside a sector that holds fifteen others,
 * and a FAT entry can share a byte with its neighbour. A device that says it is not writable is
 * refused before anything is allocated, so a read-only image cannot be left half written.
 */

/* Why the last write, create or remove was refused, as a fact rather than a list of guesses. A
 * caller that prints "it is full, or the name is a folder" sends the reader looking at their disk
 * space when the fault was something else entirely. */
static const char *fat_err;

const char *fat_error(void)
{
	return fat_err ? fat_err : "";
}

static void ferr(const char *why)
{
	fat_err = why;
}

static bool wr(struct fat_fs *fs, uint32_t lba, const uint8_t *sec)
{
	if (lba >= fs->dev->sectors)
		return false;
	return blk_write(fs->dev, lba, 1, sec);
}

/* Bytes of the FAT written back, in every copy of it. Two FATs that disagree make the volume's
 * contents depend on which one the next driver believes. */
static bool fat_put(struct fat_fs *fs, uint32_t off, const uint8_t *in, unsigned n)
{
	uint8_t sec[BLK_SECTOR];

	for (unsigned f = 0; f < fs->nfats; f++) {
		uint32_t base = fs->fat_lba + (uint32_t)f * fs->fatsz;
		const uint8_t *p = in;
		uint32_t o = off;
		unsigned left = n;

		while (left) {
			uint32_t lba = base + o / fs->bps;
			unsigned at = o % fs->bps;
			unsigned take = fs->bps - at;
			if (take > left)
				take = left;
			if (!rd(fs, lba, sec))
				return false;
			memcpy(sec + at, p, take);
			if (!wr(fs, lba, sec))
				return false;
			p += take;
			o += take;
			left -= take;
		}
	}
	return true;
}

/* The entry as stored, which is what allocation needs: 0 is free, and an end-of-chain marker is
 * not the same thing as a link. 0xFFFFFFFF means the entry could not be read. */
static uint32_t fat_raw(struct fat_fs *fs, uint32_t c)
{
	uint8_t b[4];

	if (c < 2 || c > fs->clusters + 1)
		return 0xFFFFFFFFu;
	if (fs->bits == 12) {
		uint32_t w;
		if (!fat_bytes(fs, c + c / 2, b, 2))
			return 0xFFFFFFFFu;
		w = (uint32_t)(b[0] | (b[1] << 8));
		return (c & 1) ? ((w >> 4) & 0x0FFF) : (w & 0x0FFF);
	}
	if (fs->bits == 16) {
		if (!fat_bytes(fs, c * 2, b, 2))
			return 0xFFFFFFFFu;
		return (uint32_t)(b[0] | (b[1] << 8));
	}
	if (!fat_bytes(fs, c * 4, b, 4))
		return 0xFFFFFFFFu;
	return le32(b) & 0x0FFFFFFFu;
}

static uint32_t eoc(const struct fat_fs *fs)
{
	return fs->bits == 12 ? 0x0FFFu : fs->bits == 16 ? 0xFFFFu : 0x0FFFFFFFu;
}

static bool fat_set(struct fat_fs *fs, uint32_t c, uint32_t val)
{
	uint8_t b[4];

	if (c < 2 || c > fs->clusters + 1)
		return false;
	if (fs->bits == 12) {
		uint32_t w;
		if (!fat_bytes(fs, c + c / 2, b, 2))
			return false;
		w = (uint32_t)(b[0] | (b[1] << 8));
		if (c & 1)
			w = (w & 0x000F) | ((val & 0x0FFF) << 4);
		else
			w = (w & 0xF000) | (val & 0x0FFF);
		b[0] = (uint8_t)(w & 0xFF);
		b[1] = (uint8_t)(w >> 8);
		return fat_put(fs, c + c / 2, b, 2);
	}
	if (fs->bits == 16) {
		b[0] = (uint8_t)(val & 0xFF);
		b[1] = (uint8_t)(val >> 8);
		return fat_put(fs, c * 2, b, 2);
	}
	{
		uint32_t w = fat_raw(fs, c);
		if (w == 0xFFFFFFFFu)
			return false;
		w = (w & 0xF0000000u) | (val & 0x0FFFFFFFu);
		b[0] = (uint8_t)(w & 0xFF);
		b[1] = (uint8_t)((w >> 8) & 0xFF);
		b[2] = (uint8_t)((w >> 16) & 0xFF);
		b[3] = (uint8_t)((w >> 24) & 0xFF);
		return fat_put(fs, c * 4, b, 4);
	}
}

/* Keep FAT32's free-cluster count and next-free hint in step with the FAT. A volume without the
 * sector, or with a count of 0xFFFFFFFF (meaning "not known"), is left alone. */
static void fsinfo_adjust(struct fat_fs *fs, int delta, uint32_t next_free)
{
	uint8_t sec[BLK_SECTOR];
	uint32_t count;

	if (!fs->fsinfo_lba || !rd(fs, fs->fsinfo_lba, sec))
		return;
	count = le32(sec + 488);
	if (count != 0xFFFFFFFFu) {
		if (delta < 0 && count < (uint32_t)(-delta))
			count = 0;
		else
			count = (uint32_t)((int32_t)count + delta);
		sec[488] = (uint8_t)(count & 0xFF);
		sec[489] = (uint8_t)((count >> 8) & 0xFF);
		sec[490] = (uint8_t)((count >> 16) & 0xFF);
		sec[491] = (uint8_t)((count >> 24) & 0xFF);
	}
	sec[492] = (uint8_t)(next_free & 0xFF);
	sec[493] = (uint8_t)((next_free >> 8) & 0xFF);
	sec[494] = (uint8_t)((next_free >> 16) & 0xFF);
	sec[495] = (uint8_t)((next_free >> 24) & 0xFF);
	wr(fs, fs->fsinfo_lba, sec);
}

static bool zero_cluster(struct fat_fs *fs, uint32_t c)
{
	uint8_t z[BLK_SECTOR];

	memset(z, 0, sizeof z);
	if (c < 2 || c > fs->clusters + 1)
		return false;
	for (unsigned s = 0; s < fs->spc; s++)
		if (!wr(fs, fs->data_lba + (c - 2) * fs->spc + s, z))
			return false;
	return true;
}

static uint32_t alloc_cluster(struct fat_fs *fs)
{
	for (uint32_t c = 2; c <= fs->clusters + 1; c++) {
		if (fat_raw(fs, c) != 0)
			continue;
		if (!fat_set(fs, c, eoc(fs)))
			return 0;
		if (!zero_cluster(fs, c))
			return 0;
		fsinfo_adjust(fs, -1, c + 1);
		return c;
	}
	return 0;
}

static bool free_chain(struct fat_fs *fs, uint32_t first)
{
	uint32_t c = first;
	uint32_t guard = fs->clusters + 2;

	while (c >= 2 && guard--) {
		uint32_t next = fat_chain_next(fs, c);
		if (!fat_set(fs, c, 0))
			return false;
		fsinfo_adjust(fs, 1, c);
		c = next;
	}
	return true;
}

struct dir_slot {
	uint32_t lba;
	unsigned off;
};

/* Where a name lives in a directory, for rewriting the entry in place. 1 found, 0 not there,
 * -1 the directory could not be read. */
static int find_slot(struct fat_fs *fs, uint32_t dir_cluster, const char *name,
		     struct dir_slot *out)
{
	uint8_t sec[BLK_SECTOR];
	uint32_t c = dir_cluster;
	uint32_t guard = fs->clusters + 2;
	bool fixed = fs->bits != 32 && dir_cluster == 0;
	uint32_t sectors = fixed ? (uint32_t)fs->root_ents * 32 / fs->bps : fs->spc;

	while (fixed || (c >= 2 && guard--)) {
		for (uint32_t s = 0; s < sectors; s++) {
			uint32_t lba = fixed ? fs->root_lba + s : fs->data_lba + (c - 2) * fs->spc + s;
			if (!rd(fs, lba, sec))
				return -1;
			for (unsigned o = 0; o + 32 <= fs->bps; o += 32) {
				const uint8_t *e = sec + o;
				if (e[0] == 0x00)
					return 0;
				if (e[0] == 0xE5 || e[11] == 0x0F || (e[11] & 0x08))
					continue;
				char nm[FAT_NAME_MAX];
				entry_name(e, nm, sizeof nm);
				if (ci_equal(nm, name)) {
					out->lba = lba;
					out->off = o;
					return 1;
				}
			}
		}
		if (fixed)
			break;
		c = fat_chain_next(fs, c);
	}
	return 0;
}

/* The first free entry in a directory, growing a cluster directory by one cluster when it is
 * full. A deleted entry is reused before the end marker is consumed, because the end marker is
 * what tells every reader where the directory stops. */
static bool dir_slot(struct fat_fs *fs, uint32_t dir_cluster, struct dir_slot *out)
{
	uint8_t sec[BLK_SECTOR];
	struct dir_slot del = { 0, 0 };
	bool have_del = false;
	bool fixed = fs->bits != 32 && dir_cluster == 0;
	uint32_t sectors = fixed ? (uint32_t)fs->root_ents * 32 / fs->bps : fs->spc;
	uint32_t c = dir_cluster;
	uint32_t guard = fs->clusters + 2;

	while (fixed || (c >= 2 && guard--)) {
		for (uint32_t s = 0; s < sectors; s++) {
			uint32_t lba = fixed ? fs->root_lba + s : fs->data_lba + (c - 2) * fs->spc + s;
			if (!rd(fs, lba, sec))
				return false;
			for (unsigned o = 0; o + 32 <= fs->bps; o += 32) {
				if (sec[o] == 0x00) {
					if (have_del) {
						*out = del;
						return true;
					}
					out->lba = lba;
					out->off = o;
					return true;
				}
				if (sec[o] == 0xE5 && !have_del) {
					del.lba = lba;
					del.off = o;
					have_del = true;
				}
			}
		}
		if (fixed)
			break;
		c = fat_chain_next(fs, c);
	}
	if (have_del) {
		*out = del;
		return true;
	}
	/* Full: one more cluster on the end of the chain. */
	{
		uint32_t last = dir_cluster;
		uint32_t nc;
		uint32_t next;

		while ((next = fat_chain_next(fs, last)) >= 2)
			last = next;
		nc = alloc_cluster(fs);
		if (!nc)
			return false;
		if (!fat_set(fs, last, nc))
			return false;
		out->lba = fs->data_lba + (nc - 2) * fs->spc;
		out->off = 0;
		return true;
	}
}

/* An 8.3 name for a name that came in any case. Characters a FAT directory cannot hold become an
 * underscore rather than a refusal, which is what every FAT writer does. */
static void sfn_make(const char *in, uint8_t out[11])
{
	const char *dot = NULL;
	unsigned i = 0, n = 0;

	memset(out, ' ', 11);
	/* The extension is what follows the last dot, and it is kept even when the name in front of
	 * it has to be cut: "averylongname.txt" is AVERYLON.TXT, not AVERYLON with no extension. */
	for (const char *q = in; *q; q++)
		if (*q == '.')
			dot = q;
	for (; in[i] && &in[i] != dot && n < 8; i++) {
		char c = in[i];
		if (c >= 'a' && c <= 'z')
			c = (char)(c - 'a' + 'A');
		if (c == ' ' || c == '"' || c == '*' || c == '+' || c == ',' || c == '/' || c == '.' ||
		    c == ':' || c == ';' || c == '<' || c == '=' || c == '>' || c == '?' ||
		    c == '[' || c == '\\' || c == ']' || c == '|')
			c = '_';
		out[n++] = (uint8_t)c;
	}
	if (dot) {
		for (i = (unsigned)(dot + 1 - in), n = 8; in[i] && n < 11; i++) {
			char c = in[i];
			if (c >= 'a' && c <= 'z')
				c = (char)(c - 'a' + 'A');
			out[n++] = (uint8_t)c;
		}
	}
}

static bool put_entry(struct fat_fs *fs, const struct dir_slot *slot, const uint8_t ent[32])
{
	uint8_t sec[BLK_SECTOR];

	if (!rd(fs, slot->lba, sec))
		return false;
	memcpy(sec + slot->off, ent, 32);
	return wr(fs, slot->lba, sec);
}

/* Write a cluster chain for len bytes and hand back its first cluster, 0 for an empty file. */
static bool write_chain(struct fat_fs *fs, const uint8_t *data, unsigned len, uint32_t *first)
{
	uint8_t buf[BLK_SECTOR];
	uint32_t prev = 0;
	unsigned done = 0;

	*first = 0;
	while (done < len) {
		uint32_t nc = alloc_cluster(fs);
		if (!nc) {
			ferr("the volume has no free cluster left");
			return false;
		}
		if (prev) {
			if (!fat_set(fs, prev, nc))
				return false;
		} else {
			*first = nc;
		}
		for (unsigned s = 0; s < fs->spc && done < len; s++) {
			unsigned take = len - done;
			if (take > BLK_SECTOR)
				take = BLK_SECTOR;
			memset(buf, 0, sizeof buf);
			memcpy(buf, data + done, take);
			if (!wr(fs, fs->data_lba + (nc - 2) * fs->spc + s, buf))
				return false;
			done += take;
		}
		prev = nc;
	}
	return true;
}

static bool make_node(struct fat_fs *fs, uint32_t dir_cluster, const char *name, uint8_t attr,
		      struct dir_slot *slot)
{
	uint8_t ent[32];
	struct dir_slot free_slot;
	struct fat_dirent ex;

	if (!fs || !name || !name[0] || !fs->dev->writable)
		return false;
	if (fat_find(fs, dir_cluster, name, &ex) != 0)
		return false;				/* there, or the directory would not read */
	if (!dir_slot(fs, dir_cluster, &free_slot))
		return false;
	memset(ent, 0, sizeof ent);
	sfn_make(name, ent);
	ent[11] = attr;
	if (!put_entry(fs, &free_slot, ent))
		return false;
	*slot = free_slot;
	return true;
}

/* The name the volume will actually hold, and whether that is the name it was given. A volume
 * with no long-name support stores 8.3: "my notes.txt" becomes "MY_NOTE.TXT", and a caller that
 * does not say so is a caller that quietly did something else. */
bool fat_sfn_name(const char *name, char *out, unsigned cap)
{
	uint8_t sfn[11];
	unsigned n = 0;

	if (!name || !out || cap < 13)
		return false;
	sfn_make(name, sfn);
	for (unsigned i = 0; i < 8 && sfn[i] != ' '; i++)
		out[n++] = (char)sfn[i];
	if (sfn[8] != ' ') {
		out[n++] = '.';
		for (unsigned i = 8; i < 11 && sfn[i] != ' '; i++)
			out[n++] = (char)sfn[i];
	}
	out[n] = 0;
	return ci_equal(out, name);
}

bool fat_write_file(struct fat_fs *fs, uint32_t dir_cluster, const char *name, const void *data,
		    unsigned len)
{
	if (fs && fs->bits == 32 && dir_cluster == 0)
		dir_cluster = fs->root_cluster;
	struct dir_slot slot;
	uint8_t sec[BLK_SECTOR];
	struct fat_dirent ex;
	uint32_t first = 0;
	int found;

	if (!fs || !name || !fs->dev->writable || (!data && len)) {
		ferr("the volume is not writable");
		return false;
	}
	found = fat_find(fs, dir_cluster, name, &ex);
	if (found < 0)
		return false;
	if (found == 1) {
		if (ex.dir) {
			ferr("that name is a folder on the volume");
			return false;
		}
		if (find_slot(fs, dir_cluster, name, &slot) != 1) {
			ferr("the volume holds that name but its directory entry could not be found again");
			return false;
		}
	} else if (!make_node(fs, dir_cluster, name, 0x20, &slot)) {
		ferr("the volume would not make a directory entry for it");
		return false;
	}
	if (!write_chain(fs, data, len, &first)) {
		/* Give back every cluster the failed write took, and leave the entry as it was: a chain
		 * with no entry pointing at it is space the volume can never use again. A file that was
		 * made for this write and never got one goes too, rather than sit there looking empty. */
		free_chain(fs, first);
		if (found != 1) {
			uint8_t s2[BLK_SECTOR];
			if (rd(fs, slot.lba, s2)) {
				s2[slot.off] = 0xE5;
				wr(fs, slot.lba, s2);
			}
		}
		return false;
	}
	if (found == 1) {
		/* The new chain is on the volume before the old one is let go, so a reader that looks
		 * between the two steps still sees a whole file. */
		if (!free_chain(fs, ex.first)) {
			free_chain(fs, first);
			return false;
		}
	}
	if (!rd(fs, slot.lba, sec)) {
		free_chain(fs, first);
		ferr("the volume would not read the directory sector back");
		return false;
	}
	/* The entry is patched where it stands: the name and the dates stay as they are. */
	sec[slot.off + 26] = (uint8_t)(first & 0xFF);
	sec[slot.off + 27] = (uint8_t)((first >> 8) & 0xFF);
	if (fs->bits == 32) {
		sec[slot.off + 20] = (uint8_t)((first >> 16) & 0xFF);
		sec[slot.off + 21] = (uint8_t)((first >> 24) & 0xFF);
	}
	sec[slot.off + 28] = (uint8_t)(len & 0xFF);
	sec[slot.off + 29] = (uint8_t)((len >> 8) & 0xFF);
	sec[slot.off + 30] = (uint8_t)((len >> 16) & 0xFF);
	sec[slot.off + 31] = (uint8_t)((len >> 24) & 0xFF);
	if (!wr(fs, slot.lba, sec)) {
		ferr("the volume would not write the directory sector");
		return false;
	}
	return true;
}

bool fat_mkdir(struct fat_fs *fs, uint32_t dir_cluster, const char *name)
{
	if (fs && fs->bits == 32 && dir_cluster == 0)
		dir_cluster = fs->root_cluster;
	struct dir_slot slot;
	uint8_t sec[BLK_SECTOR];
	uint32_t nc;

	if (!make_node(fs, dir_cluster, name, 0x10, &slot)) {
		ferr("the volume would not make a directory entry for it");
		return false;
	}
	nc = alloc_cluster(fs);
	if (!nc) {
		ferr("the volume has no free cluster left");
		return false;
	}
	/* "." and ".." are what make a directory a directory to every other reader. */
	memset(sec, 0, sizeof sec);
	memset(sec, ' ', 11);
	sec[0] = '.';
	sec[11] = 0x10;
	sec[26] = (uint8_t)(nc & 0xFF);
	sec[27] = (uint8_t)((nc >> 8) & 0xFF);
	if (fs->bits == 32) {
		sec[20] = (uint8_t)((nc >> 16) & 0xFF);
		sec[21] = (uint8_t)((nc >> 24) & 0xFF);
	}
	memset(sec + 32, ' ', 11);
	sec[32] = '.';
	sec[33] = '.';
	sec[43] = 0x10;
	/* A directory whose parent is the root says 0 there, on FAT12, 16 and 32 alike: the root has
	 * no cluster of its own on 12 and 16, and a FAT32 root is written as 0 too. Writing the
	 * root's first cluster here is what fsck.fat calls an invalid '..' entry. */
	{
		uint32_t parent = (fs->bits == 32 ? dir_cluster == fs->root_cluster : dir_cluster == 0)
					  ? 0 : dir_cluster;
		sec[32 + 26] = (uint8_t)(parent & 0xFF);
		sec[32 + 27] = (uint8_t)((parent >> 8) & 0xFF);
		if (fs->bits == 32) {
			sec[32 + 20] = (uint8_t)((parent >> 16) & 0xFF);
			sec[32 + 21] = (uint8_t)((parent >> 24) & 0xFF);
		}
	}
	if (!wr(fs, fs->data_lba + (nc - 2) * fs->spc, sec)) {
		free_chain(fs, nc);
		{
			uint8_t s2[BLK_SECTOR];
			if (rd(fs, slot.lba, s2)) {
				s2[slot.off] = 0xE5;
				wr(fs, slot.lba, s2);
			}
		}
		return false;
	}
	if (!rd(fs, slot.lba, sec))
		return false;
	sec[slot.off + 26] = (uint8_t)(nc & 0xFF);
	sec[slot.off + 27] = (uint8_t)((nc >> 8) & 0xFF);
	if (fs->bits == 32) {
		sec[slot.off + 20] = (uint8_t)((nc >> 16) & 0xFF);
		sec[slot.off + 21] = (uint8_t)((nc >> 24) & 0xFF);
	}
	return wr(fs, slot.lba, sec);
}

bool fat_unlink(struct fat_fs *fs, uint32_t dir_cluster, const char *name)
{
	if (fs && fs->bits == 32 && dir_cluster == 0)
		dir_cluster = fs->root_cluster;
	struct dir_slot slot;
	uint8_t sec[BLK_SECTOR];
	struct fat_dirent ex;

	if (!fs || !name || !fs->dev->writable)
		return false;
	if (!fs || !name || !fs->dev->writable) {
		ferr("the volume is not writable");
		return false;
	}
	if (fat_find(fs, dir_cluster, name, &ex) != 1) {
		ferr("the volume holds no such name");
		return false;
	}
	if (ex.dir) {
		struct fat_dirent kids[2];
		int n = fat_list(fs, ex.first, kids, 2);
		if (n < 0) {
			ferr("the folder's own contents could not be read");
			return false;
		}
		if (n != 0) {
			ferr("the folder still has something in it");
			return false;
		}
	}
	if (find_slot(fs, dir_cluster, name, &slot) != 1) {
		ferr("the volume holds that name but its directory entry could not be found again");
		return false;
	}
	if (!rd(fs, slot.lba, sec))
		return false;
	if (!free_chain(fs, ex.first))
		return false;
	sec[slot.off] = 0xE5;
	return wr(fs, slot.lba, sec);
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
