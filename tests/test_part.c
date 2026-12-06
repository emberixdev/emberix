/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The partition table, against real sector 0s.
 *
 * The two fixtures are the first sector of two images made by real tools on this machine:
 * `tests/images/mbr-dos.bin` is the MBR of an 8 MiB image `sfdisk` labelled `dos` with a type 6
 * partition at LBA 2048 and a type 7 at LBA 4096, and `tests/images/mbr-gpt.bin` is the
 * protective MBR of a GPT disk `sgdisk` created. They are byte for byte what those tools wrote,
 * which is the point: the parser is checked against a table it did not make.
 */
#include <stdio.h>
#include <string.h>
#include "harness.h"
#include "../kernel/block/part.h"

#define DISK_SECTORS 16384u          /* 8 MiB, the size both images were */

static uint8_t disk[DISK_SECTORS * BLK_SECTOR];

static bool mem_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	(void)d;
	memcpy(dst, disk + lba * BLK_SECTOR, (size_t)count * BLK_SECTOR);
	return true;
}

static bool mem_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	(void)d;
	memcpy(disk + lba * BLK_SECTOR, src, (size_t)count * BLK_SECTOR);
	return true;
}

static struct block_dev hd = { .name = "hd0", .sectors = DISK_SECTORS, .writable = true,
			       .read = mem_read, .write = mem_write };

/* A fixture, read from the file the tool wrote. */
static bool load(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	size_t n = fread(disk, 1, BLK_SECTOR, f);
	fclose(f);
	return n == BLK_SECTOR;
}

int main(void)
{
	struct part_table t;

	/* ---- a real DOS table with two partitions ---- */
	memset(disk, 0, sizeof disk);
	CHECK(load("tests/images/mbr-dos.bin"));
	blk_reset();
	part_reset();
	CHECK(blk_register(&hd));
	CHECK(part_read(&hd, &t));
	CHECK(t.valid);
	CHECK(!t.gpt);
	CHECK(t.count == 2);
	CHECK(t.p[0].used && t.p[0].type == 0x06);
	CHECK(t.p[0].start == 2048);
	CHECK(t.p[0].sectors == 1024);
	CHECK(t.p[1].used && t.p[1].type == 0x07);
	CHECK(t.p[1].start == 4096);
	CHECK(t.p[1].sectors == 1024);
	CHECK(!t.p[2].used && !t.p[3].used);
	CHECK(strcmp(part_type_name(t.p[0].type), "FAT16") == 0);
	CHECK(strcmp(part_type_name(t.p[1].type), "NTFS or exFAT") == 0);

	/* ---- each partition is its own block device, offset onto the parent ---- */
	uint8_t mark[BLK_SECTOR], back[BLK_SECTOR];
	for (unsigned i = 0; i < BLK_SECTOR; i++)
		mark[i] = (uint8_t)(i ^ 0x5A);
	CHECK(blk_write(&hd, 2048, 1, mark));            /* the first sector of partition 1 */
	CHECK(blk_write(&hd, 4096, 1, mark));            /* and of partition 2 */
	CHECK(part_register(&hd, &t, 0));
	CHECK(part_register(&hd, &t, 1));
	struct block_dev *p1 = blk_find("hd0p1"), *p2 = blk_find("hd0p2");
	CHECK(p1 != NULL && p2 != NULL);
	CHECK(p1 && p1->sectors == 1024);
	CHECK(p1 && blk_read(p1, 0, 1, back));
	CHECK(memcmp(back, mark, BLK_SECTOR) == 0);
	/* and the second partition really starts where its entry says, not one sector later */
	mark[0] ^= 0xFF;
	CHECK(blk_write(&hd, 4096, 1, mark));
	CHECK(p2 && blk_read(p2, 0, 1, back));
	CHECK(back[0] == mark[0]);
	/* a read past the end of the partition is refused, not passed to the parent */
	CHECK(p1 && !blk_read(p1, 1024, 1, back));

	/* ---- a GPT disk is seen and refused, not misread as one huge partition ---- */
	memset(disk, 0, sizeof disk);
	CHECK(load("tests/images/mbr-gpt.bin"));
	part_reset();
	CHECK(part_read(&hd, &t));
	CHECK(t.gpt);
	CHECK(!t.valid);
	CHECK(t.count == 0);

	/* ---- no signature at all ---- */
	memset(disk, 0, sizeof disk);
	part_reset();
	CHECK(!part_read(&hd, &t));
	CHECK(!t.valid);
	CHECK(t.count == 0);

	/* ---- a table that lies about where a partition ends is not followed ---- */
	memset(disk, 0, sizeof disk);
	disk[510] = 0x55;
	disk[511] = 0xAA;
	/* entry 0: type 6, start 16000, 10000 sectors, which runs past the end of a 16384 disk */
	uint8_t *e = disk + 446;
	e[4] = 0x06;
	e[8] = 16000 & 0xFF;
	e[9] = (16000 >> 8) & 0xFF;
	e[12] = 10000 & 0xFF;
	e[13] = (10000 >> 8) & 0xFF;
	part_reset();
	CHECK(part_read(&hd, &t));
	CHECK(t.count == 0);
	CHECK(!t.valid);

	/* ---- an entry starting at zero is not a partition either ---- */
	memset(disk, 0, sizeof disk);
	disk[510] = 0x55;
	disk[511] = 0xAA;
	e = disk + 446;
	e[4] = 0x0C;
	e[12] = 100;                    /* start 0, 100 sectors */
	part_reset();
	CHECK(part_read(&hd, &t));
	CHECK(t.count == 0);

	TEST_DONE();
}
