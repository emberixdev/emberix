/* SPDX-License-Identifier: Apache-2.0 */
/* NTFS, read-only.
 *
 * The shape of the work: the boot sector says where the MFT is, the MFT's first record describes
 * the volume, the fifth record is the root directory, and every directory is a B-tree of
 * attributes holding file names. A record's bytes are protected by an update sequence array, so a
 * record read off the disk is not usable until the fixup is applied.
 *
 * What this reader refuses rather than returning wrong bytes: a compressed file, an encrypted file,
 * and a file whose attributes overflow into $ATTRIBUTE_LIST (which means the record it needs is in
 * another record). Each refusal says which one it is.
 */
#ifndef KERNEL_FS_NTFS_H
#define KERNEL_FS_NTFS_H

#include <kernel.h>
#include "../block/block.h"

#define NTFS_NAME_MAX 256

struct ntfs_fs {
	struct block_dev *dev;
	uint16_t bps;			/* bytes per sector */
	uint8_t spc;			/* sectors per cluster */
	uint64_t total_sectors;
	uint64_t mft_lcn;		/* where the MFT starts, in clusters */
	uint64_t mftmirr_lcn;
	unsigned record_bytes;		/* bytes per MFT record, usually 1024 */
	unsigned index_bytes;		/* bytes per index buffer */
	uint64_t serial;
};

/* Read and check the boot sector. False when the device is not an NTFS volume. */
bool ntfs_probe(struct block_dev *d, struct ntfs_fs *fs);

/* Why a read was refused, for the shell and the tests to print. */
enum ntfs_refusal {
	NTFS_OK = 0,
	NTFS_REFUSED_COMPRESSED,
	NTFS_REFUSED_ENCRYPTED,
	NTFS_REFUSED_ATTRIBUTE_LIST,
	NTFS_REFUSED_NOT_A_RECORD,
	NTFS_REFUSED_IO,
	NTFS_REFUSED_UNSUPPORTED,
};

const char *ntfs_refusal_name(enum ntfs_refusal r);

/* A one-line description of the volume, for the shell. */
void ntfs_describe(const struct ntfs_fs *fs, char *out, unsigned max);

#endif
