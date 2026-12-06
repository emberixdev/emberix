/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Sectors, and who can read them.
 *
 * This is the seam the filesystems sit on. A driver above it asks a device for sector n and
 * gets 512 bytes or a refusal; it never talks to a controller. The ATA driver registers a
 * device backed by the hardware, and a host test registers one backed by an image in memory,
 * so the same FAT and NTFS code is proven against real images on a machine with no hardware
 * to put them on.
 *
 * A transfer that runs off the end of a device is refused, not clipped: a filesystem that
 * believes it read the last sector when it did not is the kind of bug that corrupts a volume
 * quietly.
 */
#ifndef BLOCK_BLOCK_H
#define BLOCK_BLOCK_H

#include <emberix/types.h>

#define BLK_SECTOR 512u
#define BLK_MAX    8

struct block_dev {
	char name[16];              /* "hd0", "hd0p1" for a partition */
	uint64_t sectors;
	bool writable;
	/* Whole sectors. False means the transfer did not happen, for any reason. */
	bool (*read)(struct block_dev *d, uint64_t lba, unsigned count, void *dst);
	bool (*write)(struct block_dev *d, uint64_t lba, unsigned count, const void *src);
	void *ctx;                  /* the driver's own state */
};

/* Registers a device. False when the table is full or the name is taken. */
bool blk_register(struct block_dev *d);
unsigned blk_count(void);
struct block_dev *blk_at(unsigned i);
struct block_dev *blk_find(const char *name);

/* Bounds-checked transfers. blk_write refuses on a device that is not writable. */
bool blk_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst);
bool blk_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src);

/* The test bed clears the registry between cases, so one case cannot see another's disks. */
void blk_reset(void);

#endif
