/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The block seam: registration, lookup, and the bounds rule.
 *
 * The device here is backed by memory, which is the point: the filesystems are tested against
 * real images through exactly this interface, and the ATA driver registers its own device
 * behind it. What is proven here is the part every filesystem depends on - a transfer either
 * happens whole or is refused.
 */
#include <string.h>
#include "harness.h"
#include "../kernel/block/block.h"

#define SECTORS 8u

static uint8_t disk[SECTORS * BLK_SECTOR];
static unsigned reads, writes;

static bool mem_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	(void)d;
	reads++;
	for (unsigned i = 0; i < count * BLK_SECTOR; i++)
		((uint8_t *)dst)[i] = disk[lba * BLK_SECTOR + i];
	return true;
}

static bool mem_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	(void)d;
	writes++;
	for (unsigned i = 0; i < count * BLK_SECTOR; i++)
		disk[lba * BLK_SECTOR + i] = ((const uint8_t *)src)[i];
	return true;
}

int main(void)
{
	struct block_dev hd = { .name = "hd0", .sectors = SECTORS, .writable = true,
				.read = mem_read, .write = mem_write };
	struct block_dev ro = { .name = "hd1", .sectors = SECTORS, .writable = false,
				.read = mem_read, .write = NULL };
	struct block_dev dup = { .name = "hd0", .sectors = SECTORS, .read = mem_read };

	blk_reset();
	CHECK(blk_count() == 0);
	CHECK(blk_register(&hd));
	CHECK(blk_count() == 1);
	CHECK(blk_register(&ro));
	CHECK(blk_count() == 2);
	/* a name that is already taken is refused rather than shadowing the first device */
	CHECK(!blk_register(&dup));
	CHECK(blk_count() == 2);
	CHECK(blk_find("hd0") == &hd);
	CHECK(blk_find("hd1") == &ro);
	CHECK(blk_find("hd2") == NULL);
	CHECK(blk_at(0) == &hd);
	CHECK(blk_at(1) == &ro);
	CHECK(blk_at(2) == NULL);

	/* a device with no read function cannot be registered: it could only lie */
	struct block_dev broken = { .name = "bad", .sectors = 4 };
	CHECK(!blk_register(&broken));
	CHECK(blk_find("bad") == NULL);

	/* a whole sector out and back */
	uint8_t out[BLK_SECTOR], in[BLK_SECTOR];
	for (unsigned i = 0; i < BLK_SECTOR; i++)
		out[i] = (uint8_t)(i * 7u + 3u);
	CHECK(blk_write(&hd, 3, 1, out));
	CHECK(writes == 1);
	CHECK(blk_read(&hd, 3, 1, in));
	CHECK(reads == 1);
	CHECK(memcmp(in, out, BLK_SECTOR) == 0);

	/* two sectors at once, at the last legal position */
	uint8_t two[2 * BLK_SECTOR], back[2 * BLK_SECTOR];
	for (unsigned i = 0; i < sizeof two; i++)
		two[i] = (uint8_t)(i * 11u + 5u);
	CHECK(blk_write(&hd, SECTORS - 2, 2, two));
	CHECK(blk_read(&hd, SECTORS - 2, 2, back));
	CHECK(memcmp(back, two, sizeof two) == 0);

	/* off the end is refused, and nothing reaches the device */
	unsigned r = reads, w = writes;
	CHECK(!blk_read(&hd, SECTORS, 1, in));
	CHECK(!blk_read(&hd, SECTORS - 1, 2, in));
	CHECK(!blk_write(&hd, SECTORS - 1, 2, out));
	CHECK(!blk_read(&hd, 0, 0, in));
	CHECK(reads == r && writes == w);

	/* a read-only device refuses the write and still reads */
	CHECK(!blk_write(&ro, 0, 1, out));
	CHECK(blk_read(&ro, 0, 1, in));

	/* and clearing the registry is how one case stops seeing another's disks */
	blk_reset();
	CHECK(blk_count() == 0);
	CHECK(blk_find("hd0") == NULL);
	TEST_DONE();
}
