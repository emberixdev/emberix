/* SPDX-License-Identifier: Apache-2.0 */
/*
 * ATA PIO against a model of a controller.
 *
 * There is no hardware here and no QEMU, so the driver's port layer is a table of function
 * pointers and this file is the other side of it: two buses, four positions, IDENTIFY, LBA28
 * reads and writes, an ATAPI device that must be refused, and a drive that never lets go of the
 * bus so the bounded wait can be seen to end.
 *
 * What this proves: the register sequence, the LBA28 packing, the sector transfer, the refusals,
 * and that no path in the driver can spin forever. What it cannot prove: that a real drive
 * answers the same way. That is only proven when the user boots it, and the docs say so.
 */
#include <string.h>
#include "harness.h"
#include "../kernel/drivers/ata.h"
#include "../kernel/block/block.h"

#define NSEC 8

struct fake_drive {
	bool present;
	bool atapi;
	bool stuck;                 /* never clears BSY: the timeout path */
	uint16_t identify[256];
	uint8_t data[NSEC * BLK_SECTOR];
	uint64_t nsectors;
};

struct fake_bus {
	struct fake_drive drv[2];   /* master, slave */
	uint8_t status;
	uint8_t error;
	/* A drive that takes its time: BSY stays set for this many status polls after a write
	 * finishes and after a flush, and a command written while it is busy is dropped, which is
	 * what the real thing does. Both counters are what the checks below are about. */
	unsigned busy_left;
	unsigned busy_after_write;
	unsigned busy_after_flush;
	unsigned cmd_while_busy;
	unsigned flushes;
	bool err_on_flush;
};

static struct fake_bus bus[2];
static int sel_bus, sel_slave;
static uint16_t queue[256];
static unsigned qlen, qpos;
static unsigned left;           /* sectors still to transfer in this command */
static uint8_t lba0, lba1, lba2, seccount;
static uint64_t cur_lba;
static bool writing;
static uint8_t write_buf[BLK_SECTOR];
static unsigned write_at;

static void set_identify(struct fake_drive *d, uint64_t sectors, const char *model)
{
	memset(d->identify, 0, sizeof d->identify);
	d->identify[0] = 0x0040;
	d->identify[49] = 0x0200;               /* LBA supported */
	d->identify[60] = (uint16_t)(sectors & 0xFFFF);
	d->identify[61] = (uint16_t)(sectors >> 16);
	/* the model field is 40 bytes, space padded, two characters to a word, high byte first */
	char pad[40];
	memset(pad, ' ', sizeof pad);
	size_t n = strlen(model);
	if (n > sizeof pad)
		n = sizeof pad;
	memcpy(pad, model, n);
	for (int i = 0; i < 20; i++)
		d->identify[27 + i] = (uint16_t)(((uint8_t)pad[i * 2] << 8) | (uint8_t)pad[i * 2 + 1]);
	d->nsectors = sectors;
}

static int bus_of(uint16_t port)
{
	if (port >= 0x1F0 && port <= 0x1F7)
		return 0;
	if (port >= 0x170 && port <= 0x177)
		return 1;
	return -1;
}

static struct fake_drive *cur(void)
{
	if (sel_bus < 0)
		return NULL;
	return &bus[sel_bus].drv[sel_slave & 1];
}

static void fill_queue(void)
{
	struct fake_drive *d = cur();
	if (!d || !d->present || left == 0) {
		bus[sel_bus].status &= (uint8_t)~0x08u;
		return;
	}
	for (int i = 0; i < 256; i++) {
		uint64_t off = cur_lba * BLK_SECTOR + (uint64_t)i * 2;
		queue[i] = (uint16_t)(d->data[off] | (d->data[off + 1] << 8));
	}
	qlen = 256;
	qpos = 0;
	bus[sel_bus].status |= 0x08;            /* DRQ */
}

static uint8_t f_inb(uint16_t port)
{
	int b = bus_of(port);
	if (b >= 0) {
		uint16_t reg = (uint16_t)(port - (b == 0 ? 0x1F0 : 0x170));
		struct fake_drive *d = &bus[b].drv[sel_slave & 1];
		if (reg == 7) {
			if (d->stuck)
				return 0x80;    /* BSY, forever */
			if (bus[b].busy_left) {
				bus[b].busy_left--;
				return (uint8_t)(bus[b].status | 0x80);
			}
			return bus[b].status;
		}
		if (reg == 4)
			return d->atapi ? 0x14 : lba1;
		if (reg == 5)
			return d->atapi ? 0xEB : lba2;
		if (reg == 1)
			return bus[b].error;
		return 0;
	}
	if (port == 0x3F6 || port == 0x376) {
		int bb = port == 0x3F6 ? 0 : 1;
		return bus[bb].drv[sel_slave & 1].stuck ? 0x80 : bus[bb].status;
	}
	return 0;
}

static uint16_t f_inw(uint16_t port)
{
	int b = bus_of(port);
	if (b < 0 || (uint16_t)(port - (b == 0 ? 0x1F0 : 0x170)) != 0)
		return 0;
	uint16_t w = qpos < qlen ? queue[qpos++] : 0;
	if (qpos >= qlen) {
		qpos = qlen = 0;
		if (left > 0)
			left--;
		if (left > 0) {
			cur_lba++;
			fill_queue();
		} else {
			bus[sel_bus].status &= (uint8_t)~0x08u;
		}
	}
	return w;
}

static void f_outb(uint16_t port, uint8_t v)
{
	if (port == 0x3F6 || port == 0x376) {
		int bb = port == 0x3F6 ? 0 : 1;
		if (v & 0x04) {
			bus[bb].status = 0x40;          /* DRDY after a reset */
			bus[bb].error = 0;
			sel_bus = -1;
		}
		return;
	}
	int b = bus_of(port);
	if (b < 0)
		return;
	sel_bus = b;
	uint16_t reg = (uint16_t)(port - (b == 0 ? 0x1F0 : 0x170));
	struct fake_drive *d = &bus[b].drv[sel_slave & 1];
	switch (reg) {
	case 6: sel_slave = (v >> 4) & 1; break;
	case 2: seccount = v; break;
	case 3: lba0 = v; break;
	case 4: lba1 = v; break;
	case 5: lba2 = v; break;
	case 7: {
		if (bus[b].busy_left) {
			/* a drive with BSY set is not listening: the command is lost, and the
			 * counter is what catches a driver that sends one anyway */
			bus[b].cmd_while_busy++;
			return;
		}
		if (v == 0xE7) {
			writing = false;
			if (bus[b].err_on_flush) {
				bus[b].status = 0x41;           /* DRDY | ERR */
				bus[b].error = 0x04;            /* abort */
				return;
			}
			bus[b].flushes++;
			bus[b].status = 0x40;                   /* DRDY */
			bus[b].busy_left = bus[b].busy_after_flush;
			return;
		}
		if (v == 0xEC) {
			if (!d->present) {
				bus[b].status = 0;
				return;
			}
			if (d->atapi) {
				bus[b].status = 0x40;
				return;         /* the signature in LBA1/LBA2 is what refuses it */
			}
			if (d->stuck) {
				bus[b].status = 0x80;
				return;
			}
			qlen = 256;
			qpos = 0;
			for (int i = 0; i < 256; i++)
				queue[i] = d->identify[i];
			left = 0;
			bus[b].status = 0x48;           /* DRDY | DRQ */
		} else if (v == 0x20 || v == 0x30) {
			if (!d->present) {
				bus[b].status = 0;
				return;
			}
			cur_lba = (uint64_t)lba0 | ((uint64_t)lba1 << 8) | ((uint64_t)lba2 << 16) |
				  (((uint64_t)(v == 0x20 ? 0 : 0)) << 24);
			left = seccount;
			writing = v == 0x30;
			write_at = 0;
			if (!writing)
				fill_queue();
			else
				bus[b].status = 0x48;   /* ready for the first word */
		}
		break;
	}
	default: break;
	}
}

static void f_outw(uint16_t port, uint16_t v)
{
	int b = bus_of(port);
	if (b < 0 || !writing)
		return;
	struct fake_drive *d = &bus[b].drv[sel_slave & 1];
	write_buf[write_at * 2] = (uint8_t)(v & 0xFF);
	write_buf[write_at * 2 + 1] = (uint8_t)(v >> 8);
	if (++write_at == 256) {
		write_at = 0;
		memcpy(d->data + cur_lba * BLK_SECTOR, write_buf, BLK_SECTOR);
		left--;
		cur_lba++;
		if (left == 0) {
			bus[b].status &= (uint8_t)~0x08u;
			bus[b].busy_left = bus[b].busy_after_write;
		}
	}
}

static const struct ata_ports fake = { f_inb, f_inw, f_outb, f_outw };

int main(void)
{
	/* no drives anywhere: a skip, not a hang, and nothing registered */
	memset(bus, 0, sizeof bus);
	ata_reset_state();
	blk_reset();
	sel_bus = -1;
	CHECK(ata_probe(&fake, false) == 0);
	CHECK(ata_found() == 0);
	CHECK(blk_count() == 0);

	/* one drive on the primary master, with a model string and 8 sectors of known bytes */
	memset(bus, 0, sizeof bus);
	bus[0].drv[0].present = true;
	set_identify(&bus[0].drv[0], NSEC, "FAKE DISK 2000     ");
	for (unsigned s = 0; s < NSEC; s++)
		for (unsigned i = 0; i < BLK_SECTOR; i++)
			bus[0].drv[0].data[s * BLK_SECTOR + i] = (uint8_t)(s * 16u + i);
	ata_reset_state();
	blk_reset();
	sel_bus = -1;
	CHECK(ata_probe(&fake, false) == 1);
	CHECK(ata_found() == 1);
	CHECK(blk_count() == 1);
	const struct ata_disk *d0 = ata_disk(0);
	CHECK(d0 && d0->present);
	CHECK(d0 && d0->sectors == NSEC);
	CHECK(d0 && strcmp(d0->model, "FAKE DISK 2000") == 0);

	struct block_dev *hd = blk_find("hd0");
	CHECK(hd != NULL);
	CHECK(hd && hd->sectors == NSEC);

	/* a sector read through the block seam gets the bytes the drive holds */
	uint8_t buf[BLK_SECTOR];
	CHECK(hd && blk_read(hd, 3, 1, buf));
	for (unsigned i = 0; i < BLK_SECTOR; i++)
		if (buf[i] != (uint8_t)(3 * 16u + i)) {
			CHECK(0);
			break;
		}
	CHECK(1);

	/* two sectors at once, and the second one is the next LBA */
	uint8_t two[2 * BLK_SECTOR];
	CHECK(hd && blk_read(hd, 5, 2, two));
	CHECK(two[0] == (uint8_t)(5 * 16u));
	CHECK(two[BLK_SECTOR] == (uint8_t)(6 * 16u));

	/* a write lands where the drive would put it */
	uint8_t out[BLK_SECTOR];
	for (unsigned i = 0; i < BLK_SECTOR; i++)
		out[i] = (uint8_t)(0xA0u + i);
	CHECK(hd && blk_write(hd, 7, 1, out));
	CHECK(memcmp(bus[0].drv[0].data + 7 * BLK_SECTOR, out, BLK_SECTOR) == 0);

	/* A drive that is still busy finishing a write, and that wants a flush before it calls the
	 * write done. A command sent while BSY is set is a command the drive drops, so a driver that
	 * does not wait loses the next read - which is exactly "the volume would not read the
	 * directory sector back" on a booted volume. */
	bus[0].busy_after_write = 4;
	bus[0].busy_after_flush = 2;
	unsigned flushes_before = bus[0].flushes;
	for (unsigned i = 0; i < BLK_SECTOR; i++)
		out[i] = (uint8_t)(0x10u + i);
	CHECK(hd && blk_write(hd, 4, 1, out));
	CHECK(bus[0].cmd_while_busy == 0);
	CHECK(bus[0].flushes == flushes_before + 1);
	CHECK(memcmp(bus[0].drv[0].data + 4 * BLK_SECTOR, out, BLK_SECTOR) == 0);
	CHECK(hd && blk_read(hd, 4, 1, buf) && memcmp(buf, out, BLK_SECTOR) == 0);

	/* a flush the drive refuses is a write that failed, not one that landed: the caller has to
	 * be able to say "the volume would not take it" */
	bus[0].err_on_flush = true;
	CHECK(hd && !blk_write(hd, 5, 1, out));
	bus[0].err_on_flush = false;
	bus[0].busy_after_write = 0;
	bus[0].busy_after_flush = 0;

	/* off the end is refused by the seam before any port is touched */
	CHECK(hd && !blk_read(hd, NSEC, 1, buf));

	/* an ATAPI device on the primary slave is seen and refused, not misread as a disk */
	memset(bus, 0, sizeof bus);
	bus[0].drv[0].present = true;
	set_identify(&bus[0].drv[0], NSEC, "MASTER              ");
	bus[0].drv[1].present = true;
	bus[0].drv[1].atapi = true;
	ata_reset_state();
	blk_reset();
	sel_bus = -1;
	CHECK(ata_probe(&fake, false) == 1);
	CHECK(ata_found() == 1);

	/* a drive that never clears BSY is given up on: the wait is bounded */
	memset(bus, 0, sizeof bus);
	bus[0].drv[0].present = true;
	bus[0].drv[0].stuck = true;
	set_identify(&bus[0].drv[0], NSEC, "STUCK               ");
	ata_reset_state();
	blk_reset();
	sel_bus = -1;
	CHECK(ata_probe(&fake, false) == 0);
	CHECK(ata_found() == 0);

	/* a disk on the secondary bus is found too */
	memset(bus, 0, sizeof bus);
	bus[1].drv[1].present = true;
	set_identify(&bus[1].drv[1], 2048, "SECONDARY SLAVE     ");
	ata_reset_state();
	blk_reset();
	sel_bus = -1;
	CHECK(ata_probe(&fake, false) == 1);
	CHECK(ata_disk(0) && ata_disk(0)->slave);
	CHECK(blk_find("hd0") != NULL);

	/* no port layer at all is the host build's situation: nothing, and no crash */
	ata_reset_state();
	blk_reset();
	CHECK(ata_probe(NULL, false) == 0);
	TEST_DONE();
}
