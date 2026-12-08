/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "ata.h"
#include "../block/block.h"

#ifndef HOST_TEST
#include "../arch/x86_64/cpu.h"
#endif

#define ATA_PRIMARY_IO    0x1F0
#define ATA_PRIMARY_CTL   0x3F6
#define ATA_SECONDARY_IO  0x170
#define ATA_SECONDARY_CTL 0x376

#define REG_DATA     0
#define REG_ERROR    1
#define REG_SECCOUNT 2
#define REG_LBA0     3
#define REG_LBA1     4
#define REG_LBA2     5
#define REG_DRIVE    6
#define REG_STATUS   7
#define REG_COMMAND  7

#define ST_ERR  0x01
#define ST_DRQ  0x08
#define ST_DF   0x20
#define ST_DRDY 0x40
#define ST_BSY  0x80

#define CMD_READ_PIO  0x20
#define CMD_WRITE_PIO 0x30
#define CMD_IDENTIFY  0xEC
#define CMD_FLUSH     0xE7

/* Every wait in this file is a budget of port reads, never a clock: it cannot hang the machine,
 * and on a slow machine it is generous. A million reads is well under a second on any PC this
 * runs on and long past any real drive's answer. */
#define ATA_POLL_BUDGET 1000000u

struct disk_state {
	bool present;
	bool slave;
	uint16_t io;
	uint16_t ctl;
	uint64_t sectors;
	const struct ata_ports *p;
};

static struct ata_disk found[ATA_MAX_DISKS];
static struct disk_state states[ATA_MAX_DISKS];
static struct block_dev devs[ATA_MAX_DISKS];
static unsigned nfound;

unsigned ata_found(void) { return nfound; }

const struct ata_disk *ata_disk(unsigned i) { return i < ATA_MAX_DISKS ? &found[i] : NULL; }

void ata_reset_state(void)
{
	for (unsigned i = 0; i < ATA_MAX_DISKS; i++) {
		memset(&found[i], 0, sizeof found[i]);
		memset(&states[i], 0, sizeof states[i]);
		memset(&devs[i], 0, sizeof devs[i]);
	}
	nfound = 0;
}

#ifndef HOST_TEST
static uint8_t hw_inb(uint16_t p) { return inb(p); }
static uint16_t hw_inw(uint16_t p) { return inw(p); }
static void hw_outb(uint16_t p, uint8_t v) { outb(p, v); }
static void hw_outw(uint16_t p, uint16_t v) { outw(p, v); }

const struct ata_ports *ata_hw_ports(void)
{
	static const struct ata_ports hw = { hw_inb, hw_inw, hw_outb, hw_outw };
	return &hw;
}
#else
const struct ata_ports *ata_hw_ports(void) { return NULL; }
#endif

/* 400 ns after a drive select: four reads of the status port is the traditional way to spend
 * it without a timer. */
static void settle(const struct ata_ports *p, uint16_t io)
{
	for (int i = 0; i < 4; i++)
		(void)p->inb(io + REG_STATUS);
}

/* Wait for BSY to clear. 0 when it did, -1 when the drive reported an error, -2 on timeout. */
static int wait_idle(const struct ata_ports *p, uint16_t io)
{
	for (uint32_t i = 0; i < ATA_POLL_BUDGET; i++) {
		uint8_t st = p->inb(io + REG_STATUS);
		if (!(st & ST_BSY))
			return (st & (ST_ERR | ST_DF)) ? -1 : 0;
	}
	return -2;
}

/* Wait for BSY clear and DRQ set: the drive has a sector for us. */
static int wait_data(const struct ata_ports *p, uint16_t io)
{
	for (uint32_t i = 0; i < ATA_POLL_BUDGET; i++) {
		uint8_t st = p->inb(io + REG_STATUS);
		if (st & (ST_ERR | ST_DF))
			return -1;
		if (!(st & ST_BSY) && (st & ST_DRQ))
			return 0;
	}
	return -2;
}

/* SRST, then wait for both drives to let go of the bus. This is what stops a machine that was
 * left mid-transfer by the firmware from hanging on the first read. */
static void bus_reset(const struct ata_ports *p, uint16_t io, uint16_t ctl)
{
	p->outb(ctl, 0x04);
	for (int i = 0; i < 20; i++)
		(void)p->inb(ctl);          /* a few microseconds */
	p->outb(ctl, 0x00);
	(void)wait_idle(p, io);
}

/* IDENTIFY DEVICE into 256 words. 0 on success, negative when there is no drive there or it is
 * something this driver does not read (an ATAPI device, for instance). */
static int identify(const struct ata_ports *p, uint16_t io, bool slave, uint16_t words[256])
{
	p->outb(io + REG_DRIVE, (uint8_t)(0xA0 | (slave ? 0x10 : 0x00)));
	settle(p, io);
	p->outb(io + REG_SECCOUNT, 0);
	p->outb(io + REG_LBA0, 0);
	p->outb(io + REG_LBA1, 0);
	p->outb(io + REG_LBA2, 0);
	p->outb(io + REG_COMMAND, CMD_IDENTIFY);
	uint8_t st = p->inb(io + REG_STATUS);
	if (st == 0)
		return -1;                  /* nothing on this position */
	if (wait_idle(p, io))
		return -1;
	/* an ATAPI device answers IDENTIFY with a signature in the LBA registers */
	if (p->inb(io + REG_LBA1) || p->inb(io + REG_LBA2))
		return -2;
	if (wait_data(p, io))
		return -1;
	for (int i = 0; i < 256; i++)
		words[i] = p->inw(io + REG_DATA);
	return 0;
}

static bool pio_read(struct block_dev *d, uint64_t lba, unsigned count, void *dst)
{
	struct disk_state *s = d->ctx;
	const struct ata_ports *p = s->p;
	if (!p || count == 0 || count > 255 || lba > 0x0FFFFFFFULL)
		return false;
	/* The drive may still be finishing the last command - a write it was handed a moment ago -
	 * and a drive with BSY set drops whatever is written to its command register. The delay
	 * below is the select settling time, not a wait: the wait is the poll. */
	if (wait_idle(p, s->io))
		return false;
	p->outb(s->io + REG_DRIVE, (uint8_t)(0xE0 | (s->slave ? 0x10 : 0x00) |
					     (uint8_t)((lba >> 24) & 0x0F)));
	settle(p, s->io);
	p->outb(s->io + REG_SECCOUNT, (uint8_t)count);
	p->outb(s->io + REG_LBA0, (uint8_t)(lba & 0xFF));
	p->outb(s->io + REG_LBA1, (uint8_t)((lba >> 8) & 0xFF));
	p->outb(s->io + REG_LBA2, (uint8_t)((lba >> 16) & 0xFF));
	p->outb(s->io + REG_COMMAND, CMD_READ_PIO);
	uint8_t *out = dst;
	for (unsigned sec = 0; sec < count; sec++) {
		if (wait_data(p, s->io))
			return false;
		for (int i = 0; i < 256; i++) {
			uint16_t w = p->inw(s->io + REG_DATA);
			out[sec * BLK_SECTOR + i * 2] = (uint8_t)(w & 0xFF);
			out[sec * BLK_SECTOR + i * 2 + 1] = (uint8_t)(w >> 8);
		}
		/* the drive clears DRQ and raises BSY between sectors */
		if (sec + 1 < count && wait_idle(p, s->io))
			return false;
	}
	return true;
}

static bool pio_write(struct block_dev *d, uint64_t lba, unsigned count, const void *src)
{
	struct disk_state *s = d->ctx;
	const struct ata_ports *p = s->p;
	if (!p || count == 0 || count > 255 || lba > 0x0FFFFFFFULL)
		return false;
	if (wait_idle(p, s->io))
		return false;
	p->outb(s->io + REG_DRIVE, (uint8_t)(0xE0 | (s->slave ? 0x10 : 0x00) |
					     (uint8_t)((lba >> 24) & 0x0F)));
	settle(p, s->io);
	p->outb(s->io + REG_SECCOUNT, (uint8_t)count);
	p->outb(s->io + REG_LBA0, (uint8_t)(lba & 0xFF));
	p->outb(s->io + REG_LBA1, (uint8_t)((lba >> 8) & 0xFF));
	p->outb(s->io + REG_LBA2, (uint8_t)((lba >> 16) & 0xFF));
	p->outb(s->io + REG_COMMAND, CMD_WRITE_PIO);
	const uint8_t *in = src;
	for (unsigned sec = 0; sec < count; sec++) {
		if (wait_data(p, s->io))
			return false;
		for (int i = 0; i < 256; i++) {
			uint16_t w = (uint16_t)(in[sec * BLK_SECTOR + i * 2] |
						(in[sec * BLK_SECTOR + i * 2 + 1] << 8));
			p->outw(s->io + REG_DATA, w);
		}
		if (sec + 1 < count && wait_idle(p, s->io))
			return false;
	}
	/* The last sector's data is in the drive's hands, not on the disk. A write is not done until
	 * the drive says it is, and the drive's own cache has to be flushed before the data survives
	 * a power cut: handing the bytes over and returning is how a volume ends up with a directory
	 * entry the drive never wrote. Both waits are the same budget as every other wait here. */
	if (wait_idle(p, s->io))
		return false;
	p->outb(s->io + REG_COMMAND, CMD_FLUSH);
	if (wait_idle(p, s->io))
		return false;
	return true;
}

/* IDENTIFY's model string is byteswapped inside each word, and padded with spaces. */
static void model_string(const uint16_t *w, char *out, size_t cap)
{
	size_t o = 0;
	for (int i = 27; i <= 46 && o + 1 < cap; i++) {
		char a = (char)(w[i] >> 8), b = (char)(w[i] & 0xFF);
		if (a == 0)
			break;
		out[o++] = a;
		if (b == 0 || o + 1 >= cap)
			break;
		out[o++] = b;
	}
	while (o > 0 && out[o - 1] == ' ')
		o--;
	out[o] = 0;
}

static void probe_one(const struct ata_ports *p, uint16_t io, uint16_t ctl, bool slave, bool log)
{
	uint16_t w[256];
	if (identify(p, io, slave, w))
		return;
	uint64_t sectors = (uint64_t)w[60] | ((uint64_t)w[61] << 16);
	if (sectors == 0 || nfound >= ATA_MAX_DISKS)
		return;
	struct disk_state *s = &states[nfound];
	s->present = true;
	s->slave = slave;
	s->io = io;
	s->ctl = ctl;
	s->sectors = sectors;
	s->p = p;
	struct ata_disk *d = &found[nfound];
	d->present = true;
	d->slave = slave;
	d->io = io;
	d->sectors = sectors;
	model_string(w, d->model, sizeof d->model);
	struct block_dev *b = &devs[nfound];
	b->sectors = sectors;
	b->writable = true;
	b->read = pio_read;
	b->write = pio_write;
	b->ctx = s;
	b->name[0] = 'h';
	b->name[1] = 'd';
	b->name[2] = (char)('0' + (char)nfound);
	b->name[3] = 0;
	if (blk_register(b))
		nfound++;
	if (log) {
#ifndef HOST_TEST
		kprintf("       %s: %s, %lu sectors (%lu MiB), LBA28%s\n", b->name,
			d->model[0] ? d->model : "an unnamed drive", (unsigned long)sectors,
			(unsigned long)(sectors / 2048), slave ? ", slave" : "");
#else
		(void)slave;
#endif
	}
}

unsigned ata_probe(const struct ata_ports *ports, bool log)
{
	ata_reset_state();
	if (!ports)
		return 0;
	bus_reset(ports, ATA_PRIMARY_IO, ATA_PRIMARY_CTL);
	bus_reset(ports, ATA_SECONDARY_IO, ATA_SECONDARY_CTL);
	probe_one(ports, ATA_PRIMARY_IO, ATA_PRIMARY_CTL, false, log);
	probe_one(ports, ATA_PRIMARY_IO, ATA_PRIMARY_CTL, true, log);
	probe_one(ports, ATA_SECONDARY_IO, ATA_SECONDARY_CTL, false, log);
	probe_one(ports, ATA_SECONDARY_IO, ATA_SECONDARY_CTL, true, log);
	return nfound;
}
