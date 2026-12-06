/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The NTFS volume header, against a volume mkntfs made here.
 *
 * tests/images/ntfs-8mb.img is 8 MiB, 512 byte sectors, 4 KiB clusters, and holds two files put
 * there by ntfscp. This checks what the boot sector says against what mkntfs actually wrote; the
 * MFT walk and the directory index are checked in the same test as they land.
 */
#include <stdio.h>
#include <string.h>
#include "harness.h"
#include "../kernel/fs/ntfs.h"

static FILE *img;

static bool mem_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	(void)d;
	if (fseek(img, (long)(lba * BLK_SECTOR), SEEK_SET) != 0)
		return false;
	return fread(dst, BLK_SECTOR, count, img) == count;
}

static bool mem_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	(void)d;
	(void)lba;
	(void)count;
	(void)src;
	return false;
}

static struct block_dev hd = { .name = "hd1", .sectors = 16384, .writable = false,
			       .read = mem_read, .write = mem_write };

int main(void)
{
	struct ntfs_fs fs;

	img = fopen("tests/images/ntfs-8mb.img", "rb");
	CHECK(img != NULL);
	blk_reset();
	CHECK(blk_register(&hd));

	CHECK(ntfs_probe(&hd, &fs));
	CHECK(fs.bps == 512);
	CHECK(fs.spc == 8);			/* 4 KiB clusters */
	CHECK(fs.total_sectors == 16383	/* the last sector holds the backup boot sector */);
	CHECK(fs.record_bytes == 1024);		/* mkntfs's default, stored as 2^-10 */
	CHECK(fs.index_bytes == 4096);
	CHECK(fs.mft_lcn > 0 && fs.mft_lcn < fs.total_sectors / fs.spc);
	CHECK(fs.mftmirr_lcn > 0);
	CHECK(fs.serial != 0);

	char line[128];
	ntfs_describe(&fs, line, sizeof line);
	CHECK(strstr(line, "NTFS") != NULL);
	CHECK(strstr(line, "4096 bytes per cluster") != NULL);

	/* a volume that is not NTFS is refused */
	{
		/* a FAT volume must not be mistaken for NTFS */
		FILE *keep = img;
		img = fopen("tests/images/fat12-floppy.img", "rb");
		CHECK(img != NULL);
		struct ntfs_fs other;
		CHECK(!ntfs_probe(&hd, &other));
		if (img)
			fclose(img);
		img = keep;
	}

	CHECK(strstr(ntfs_refusal_name(NTFS_REFUSED_COMPRESSED), "not supported") != NULL);
	CHECK(strstr(ntfs_refusal_name(NTFS_REFUSED_ENCRYPTED), "not supported") != NULL);
	CHECK(strstr(ntfs_refusal_name(NTFS_REFUSED_ATTRIBUTE_LIST), "not supported") != NULL);

	if (img)
		fclose(img);
	TEST_DONE();
}
