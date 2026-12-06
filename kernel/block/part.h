/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The partition table in sector 0.
 *
 * A disk is one block device; the filesystems live in the partitions inside it. This reads the
 * master boot record, hands back the four primary entries, and can register each one as its own
 * block device so a filesystem driver never has to know it is on a partition.
 *
 * GPT is detected (by the protective 0xEE entry in the MBR) and refused rather than misparsed:
 * reading a GPT disk as if it were DOS would find one enormous fake partition that mounts
 * nothing, and saying "GPT, not supported" is more useful than a mystery.
 */
#ifndef BLOCK_PART_H
#define BLOCK_PART_H

#include <emberix/types.h>
#include "block.h"

#define PART_MAX 4

struct part_entry {
	bool used;
	uint8_t type;               /* the MBR type byte */
	uint64_t start;             /* LBA on the parent */
	uint64_t sectors;
};

struct part_table {
	bool valid;                 /* a DOS table was found and understood */
	bool gpt;                   /* a GPT disk: seen and refused */
	unsigned count;
	struct part_entry p[PART_MAX];
};

/* Reads sector 0 of d. False when there is no 0x55AA signature at all. */
bool part_read(struct block_dev *d, struct part_table *t);

/* Registers partition `index` as a block device named "<parent>p<index+1>". */
bool part_register(struct block_dev *d, const struct part_table *t, unsigned index);

/* For the shell and for the log. */
const char *part_type_name(uint8_t type);

/* The test bed clears the registry between cases. */
void part_reset(void);

#endif
