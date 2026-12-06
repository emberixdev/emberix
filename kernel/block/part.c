/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "part.h"

#define PART_SIG 0xAA55u
#define PART_TABLE_AT 446
#define PART_ENTRY_SIZE 16
#define PART_GPT_PROTECTIVE 0xEE

struct part_dev {
	struct block_dev dev;
	struct block_dev *parent;
	uint64_t start;
};

static struct part_dev pdevs[PART_MAX * 2];
static unsigned npdevs;

void part_reset(void)
{
	for (unsigned i = 0; i < sizeof pdevs / sizeof pdevs[0]; i++)
		memset(&pdevs[i], 0, sizeof pdevs[i]);
	npdevs = 0;
}

const char *part_type_name(uint8_t t)
{
	switch (t) {
	case 0x01: return "FAT12";
	case 0x04: return "FAT16 (small)";
	case 0x06: return "FAT16";
	case 0x07: return "NTFS or exFAT";
	case 0x0B: return "FAT32 (CHS)";
	case 0x0C: return "FAT32 (LBA)";
	case 0x0E: return "FAT16 (LBA)";
	case 0x05: return "extended";
	case 0x0F: return "extended (LBA)";
	case 0x82: return "Linux swap";
	case 0x83: return "Linux";
	case 0xEE: return "GPT protective";
	default: return "unknown";
	}
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

bool part_read(struct block_dev *d, struct part_table *t)
{
	if (!d || !t)
		return false;
	memset(t, 0, sizeof *t);
	uint8_t sec[BLK_SECTOR];
	if (!blk_read(d, 0, 1, sec))
		return false;
	if ((uint16_t)(sec[510] | (sec[511] << 8)) != PART_SIG)
		return false;
	for (unsigned i = 0; i < PART_MAX; i++) {
		const uint8_t *e = sec + PART_TABLE_AT + i * PART_ENTRY_SIZE;
		uint8_t type = e[4];
		uint64_t start = le32(e + 8);
		uint64_t sectors = le32(e + 12);
		if (type == PART_GPT_PROTECTIVE) {
			t->gpt = true;
			t->valid = false;
			return true;
		}
		if (type == 0 || sectors == 0)
			continue;
		/* An entry that runs off the end of the disk is not usable, and following it
		 * would read whatever is behind the disk. */
		if (start == 0 || start >= d->sectors || sectors > d->sectors - start)
			continue;
		t->p[i].used = true;
		t->p[i].type = type;
		t->p[i].start = start;
		t->p[i].sectors = sectors;
		t->count++;
	}
	t->valid = t->count > 0;
	return true;
}

static bool part_read_fn(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	struct part_dev *p = d->ctx;
	return blk_read(p->parent, p->start + lba, count, dst);
}

static bool part_write_fn(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	struct part_dev *p = d->ctx;
	return blk_write(p->parent, p->start + lba, count, src);
}

bool part_register(struct block_dev *d, const struct part_table *t, unsigned index)
{
	if (!d || !t || index >= PART_MAX || !t->p[index].used)
		return false;
	if (npdevs >= sizeof pdevs / sizeof pdevs[0])
		return false;
	struct part_dev *p = &pdevs[npdevs];
	memset(p, 0, sizeof *p);
	p->parent = d;
	p->start = t->p[index].start;
	/* the name is the parent's and the partition's place in the table: hd1p2 */
	size_t n = 0;
	while (d->name[n] && n < sizeof p->dev.name - 3) {
		p->dev.name[n] = d->name[n];
		n++;
	}
	p->dev.name[n++] = 'p';
	p->dev.name[n++] = (char)('1' + (char)index);
	p->dev.name[n] = 0;
	p->dev.sectors = t->p[index].sectors;
	p->dev.writable = d->writable;
	p->dev.read = part_read_fn;
	p->dev.write = part_write_fn;
	p->dev.ctx = p;
	if (!blk_register(&p->dev))
		return false;
	npdevs++;
	return true;
}
