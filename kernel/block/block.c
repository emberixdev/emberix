/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "block.h"

static struct block_dev *devs[BLK_MAX];
static unsigned ndevs;

void blk_reset(void)
{
	for (unsigned i = 0; i < BLK_MAX; i++)
		devs[i] = NULL;
	ndevs = 0;
}

static bool same(const char *a, const char *b)
{
	while (*a && *b && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

bool blk_register(struct block_dev *d)
{
	if (!d || !d->read || d->sectors == 0)
		return false;
	if (blk_find(d->name))
		return false;
	for (unsigned i = 0; i < BLK_MAX; i++)
		if (!devs[i]) {
			devs[i] = d;
			ndevs++;
			return true;
		}
	return false;
}

unsigned blk_count(void) { return ndevs; }

struct block_dev *blk_at(unsigned i)
{
	unsigned seen = 0;
	for (unsigned k = 0; k < BLK_MAX; k++) {
		if (!devs[k])
			continue;
		if (seen++ == i)
			return devs[k];
	}
	return NULL;
}

struct block_dev *blk_find(const char *name)
{
	if (!name)
		return NULL;
	for (unsigned i = 0; i < BLK_MAX; i++)
		if (devs[i] && same(devs[i]->name, name))
			return devs[i];
	return NULL;
}

/* A transfer is inside the device when its first sector is and its last one is: the check is
 * done once here so no filesystem has to repeat it. */
static bool inside(struct block_dev *d, uint64_t lba, unsigned count)
{
	if (!d || count == 0)
		return false;
	if (lba >= d->sectors)
		return false;
	return count <= d->sectors - lba;
}

bool blk_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	if (!dst || !inside(d, lba, count))
		return false;
	return d->read(d, lba, count, dst);
}

bool blk_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	if (!src || !d || !d->writable || !d->write || !inside(d, lba, count))
		return false;
	return d->write(d, lba, count, src);
}
