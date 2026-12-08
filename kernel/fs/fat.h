/* SPDX-License-Identifier: Apache-2.0 */
/* FAT12, FAT16 and FAT32, read-only.
 *
 * The rules this follows: a volume this driver cannot read is refused by name rather than
 * returning bytes that are not the file, and a chain that loops or points outside the volume
 * stops the read instead of being followed. FAT32 is in the same parser as 12 and 16 because the
 * difference is the width of a FAT entry, not the shape of the volume; what is refused is a
 * cluster size or sector size this driver has not been tested against.
 */
#ifndef KERNEL_FS_FAT_H
#define KERNEL_FS_FAT_H

#include <kernel.h>
#include "../block/block.h"

#define FAT_NAME_MAX 256
#define FAT_MAX_LIST 64

struct fat_fs {
	struct block_dev *dev;
	uint16_t bps;			/* bytes per sector, 512 only for now */
	uint8_t spc;			/* sectors per cluster */
	uint16_t reserved;
	uint8_t nfats;
	uint16_t root_ents;		/* 0 on FAT32 */
	uint32_t total_sectors;
	uint32_t fatsz;			/* sectors per FAT */
	uint32_t fat_lba;
	uint32_t root_lba;		/* FAT12/16 fixed root, 0 on FAT32 */
	uint32_t data_lba;
	uint32_t root_cluster;		/* FAT32 only */
	uint32_t clusters;		/* data clusters on the volume */
	unsigned bits;			/* 12, 16 or 32 */
	uint32_t fsinfo_lba;		/* FAT32's free-cluster hint sector, 0 when there is none */
};

struct fat_dirent {
	char name[FAT_NAME_MAX];	/* long name when there is one, else 8.3 */
	uint8_t attr;
	uint32_t size;
	uint32_t first;
	bool dir;
};

/* Parse the boot sector of a block device. False when it is not a FAT volume this driver reads;
 * fs->bits says which FAT it is when it is. */
bool fat_probe(struct block_dev *d, struct fat_fs *fs);

/* List one directory. dir_cluster is 0 for the root of a FAT12/16 volume. Returns the number of
 * entries written, or -1 when the directory could not be read. */
int fat_list(struct fat_fs *fs, uint32_t dir_cluster, struct fat_dirent *out, unsigned max);

/* Find one name in a directory, comparing the long name case-insensitively and the 8.3 name
 * exactly. Returns 1 when found. */
int fat_find(struct fat_fs *fs, uint32_t dir_cluster, const char *name, struct fat_dirent *out);

/* Read a file's bytes. Returns the number of bytes written, or -1 when the chain or the read
 * failed. *got is the file's real size when it is larger than the buffer. */
int fat_read_file(struct fat_fs *fs, const struct fat_dirent *e, void *buf, unsigned max);

/* The next cluster in a chain, or 0 at the end of it. */
uint32_t fat_chain_next(struct fat_fs *fs, uint32_t cluster);

/* A one-line description of the volume, for the shell. */
void fat_describe(const struct fat_fs *fs, char *out, unsigned max);

/* Why the last write, create or remove was refused, in one sentence; empty when it was not. */
const char *fat_error(void);

/* The 8.3 name the volume will store for a name, written to out (13 bytes is enough), and true
 * when that is the name it was given. False means the volume cannot hold the name as typed. */
bool fat_sfn_name(const char *name, char *out, unsigned cap);

/* Create a file, or replace the contents of one that is already there, in the directory
 * dir_cluster (0 is the root of a FAT12/16 volume). False on a device that is not writable, on a
 * name that is already a directory, or when the volume has no free cluster. Names are written as
 * 8.3 in the volume's own case; the long name a caller passes is only used to find the entry. */
bool fat_write_file(struct fat_fs *fs, uint32_t dir_cluster, const char *name, const void *data,
		    unsigned len);

/* A directory with its "." and ".." entries. */
bool fat_mkdir(struct fat_fs *fs, uint32_t dir_cluster, const char *name);

/* Mark a name deleted and give its clusters back. A directory is removed only when it is empty,
 * so an unlink can never orphan a subtree. */
bool fat_unlink(struct fat_fs *fs, uint32_t dir_cluster, const char *name);

/* Part of a file, by offset, so a caller handing out bytes a page at a time does not walk the
 * chain from the start for every read. */
int fat_read_at(struct fat_fs *fs, uint32_t first, uint32_t size, uint32_t off, void *buf,
		unsigned len);

#endif
