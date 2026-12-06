/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "ntfs.h"

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint64_t le64(const uint8_t *p)
{
	uint64_t v = 0;
	for (unsigned i = 0; i < 8; i++)
		v |= (uint64_t)p[i] << (8 * i);
	return v;
}

const char *ntfs_refusal_name(enum ntfs_refusal r)
{
	switch (r) {
	case NTFS_OK: return "ok";
	case NTFS_REFUSED_COMPRESSED: return "not supported: the file is compressed";
	case NTFS_REFUSED_ENCRYPTED: return "not supported: the file is encrypted";
	case NTFS_REFUSED_ATTRIBUTE_LIST: return "not supported: the file's attributes overflow into $ATTRIBUTE_LIST";
	case NTFS_REFUSED_NOT_A_RECORD: return "not an MFT record";
	case NTFS_REFUSED_IO: return "the disk did not read";
	case NTFS_REFUSED_UNSUPPORTED: return "not supported by this reader";
	}
	return "unknown";
}

bool ntfs_probe(struct block_dev *d, struct ntfs_fs *fs)
{
	uint8_t sec[BLK_SECTOR];
	if (!d || !fs)
		return false;
	memset(fs, 0, sizeof *fs);
	if (!blk_read(d, 0, 1, sec))
		return false;
	if (sec[510] != 0x55 || sec[511] != 0xAA)
		return false;
	/* "NTFS    " at offset 3 is what tells an NTFS volume from anything else with a 55 aa. */
	static const char oem[8] = { 'N', 'T', 'F', 'S', ' ', ' ', ' ', ' ' };
	for (unsigned i = 0; i < 8; i++)
		if (sec[3 + i] != (uint8_t)oem[i])
			return false;
	fs->dev = d;
	fs->bps = le16(sec + 0x0B);
	int8_t spc = (int8_t)sec[0x0D];
	fs->total_sectors = le64(sec + 0x28);
	fs->mft_lcn = le64(sec + 0x30);
	fs->mftmirr_lcn = le64(sec + 0x38);
	int8_t rpc = (int8_t)sec[0x40];
	int8_t ipc = (int8_t)sec[0x44];
	fs->serial = le64(sec + 0x48);

	if (fs->bps != BLK_SECTOR)
		return false;			/* a 1024 or 4096 byte sector volume is refused */
	if (spc < 1 || spc > 64)
		return false;
	fs->spc = (uint8_t)spc;
	if (!fs->total_sectors || fs->total_sectors > d->sectors)
		return false;
	if (fs->mft_lcn == 0 || fs->mft_lcn >= fs->total_sectors / fs->spc)
		return false;
	/* A positive count is clusters; a negative one is 2^-n bytes, which is how a 1 KiB record is
	 * stored on a volume with 4 KiB clusters. */
	if (rpc > 0)
		fs->record_bytes = (unsigned)rpc * fs->bps * fs->spc;
	else if (rpc < 0 && -rpc < 31)
		fs->record_bytes = 1u << (-rpc);
	else
		return false;
	if (ipc > 0)
		fs->index_bytes = (unsigned)ipc * fs->bps * fs->spc;
	else if (ipc < 0 && -ipc < 31)
		fs->index_bytes = 1u << (-ipc);
	else
		return false;
	if (fs->record_bytes < 512 || fs->record_bytes > 4096)
		return false;
	if (fs->index_bytes < 512 || fs->index_bytes > 65536)
		return false;
	return true;
}

static void put_str(char *out, unsigned max, unsigned *n, const char *s)
{
	while (s && *s && *n + 1 < max)
		out[(*n)++] = *s++;
}

static void put_num(char *out, unsigned max, unsigned *n, unsigned long long v)
{
	char num[24];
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

void ntfs_describe(const struct ntfs_fs *fs, char *out, unsigned max)
{
	if (!out || !max)
		return;
	unsigned n = 0;
	put_str(out, max, &n, "NTFS, ");
	put_num(out, max, &n, (unsigned long long)fs->bps * fs->spc);
	put_str(out, max, &n, " bytes per cluster, MFT at cluster ");
	put_num(out, max, &n, (unsigned long long)fs->mft_lcn);
	put_str(out, max, &n, ", ");
	put_num(out, max, &n, fs->record_bytes);
	put_str(out, max, &n, " byte records");
	out[n] = 0;
}
