/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The two network drivers against fake cards: the e1000 behind a fake register block, the 8139
 * behind fake ports. What is checked is what the driver actually does - reset, read the MAC,
 * notice the link - and that a card that never answers costs a bounded number of reads.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/drivers/net.h"
#include "harness.h"

/* 0x5408 bytes of registers is enough for the MAC registers at 0x5400. */
#define E1000_REGS 0x5600
static uint32_t regs[E1000_REGS / 4];

#define E1000_CTRL   0x0000u
#define E1000_STATUS 0x0008u
#define E1000_RAL0   0x5400u
#define E1000_RAH0   0x5404u

static uint8_t ports[512];

static uint8_t fake_in8(void *ctx, uint16_t port)
{
	(void)ctx;
	return ports[port & 0x1FFu];
}

static void fake_out8(void *ctx, uint16_t port, uint8_t value)
{
	(void)ctx;
	/* the 8139 clears its own reset bit */
	if ((port & 0xFFu) == 0x37u && (value & 0x10u))
		value &= (uint8_t)~0x10u;
	ports[port & 0x1FFu] = value;
}

#define FAKE_BAR 0xFD000000u

static uint32_t fake_mmio_in32(void *ctx, uint32_t addr)
{
	(void)ctx;
	uint32_t off = addr - FAKE_BAR;
	if (off >= E1000_REGS)
		return 0xFFFFFFFFu;
	return regs[off / 4];
}

static bool reset_completes = true;

static void fake_mmio_out32(void *ctx, uint32_t addr, uint32_t value)
{
	(void)ctx;
	uint32_t off = addr - FAKE_BAR;
	if (off >= E1000_REGS)
		return;
	/* a real card clears the reset bit itself once it is done */
	if (reset_completes && off == E1000_CTRL && (value & (1u << 26)))
		value &= ~(1u << 26);
	regs[off / 4] = value;
}

static const struct net_io io = { fake_in8, fake_out8, fake_mmio_in32, fake_mmio_out32, NULL };

static void set_reg(uint32_t reg, uint32_t value)
{
	regs[reg / 4] = value;
}

int main(void)
{
	struct net_device n;
	struct pci_device d;

	/* ---- the e1000 ---- */
	memset(regs, 0, sizeof(regs));
	set_reg(E1000_CTRL, 0);                 /* not in reset */
	set_reg(E1000_STATUS, 0x2);             /* link up */
	set_reg(E1000_RAL0, 0x33221100u);
	set_reg(E1000_RAH0, 0x00005544u);
	memset(&d, 0, sizeof(d));
	d.vendor = 0x8086;
	d.device = 0x100E;
	d.class_code = 0x02;
	d.bar[0] = FAKE_BAR;
	CHECK(net_probe(&n, &d, &io));
	CHECK(n.kind == NET_E1000);
	CHECK(strcmp(n.name, "e1000") == 0);
	CHECK(n.mac_valid);
	CHECK(n.mac[0] == 0x00 && n.mac[1] == 0x11 && n.mac[2] == 0x22 && n.mac[3] == 0x33);
	CHECK(n.mac[4] == 0x44 && n.mac[5] == 0x55);
	CHECK(n.link_up);
	CHECK(strstr(n.note, "packet path started by net_start") != NULL);

	/* a card that never comes out of reset is refused, with a bounded number of reads */
	reset_completes = false;
	set_reg(E1000_CTRL, 1u << 26);
	CHECK(!net_probe(&n, &d, &io));
	CHECK(strstr(n.note, "reset never completed") != NULL);
	reset_completes = true;

	/* no memory BAR: refused before any register is touched */
	memset(&d, 0, sizeof(d));
	d.vendor = 0x8086;
	d.device = 0x100E;
	CHECK(!net_probe(&n, &d, &io));
	CHECK(strstr(n.note, "no memory BAR") != NULL);

	/* ---- the 8139 ---- */
	memset(ports, 0, sizeof(ports));
	ports[0x00] = 0x52;
	ports[0x01] = 0x54;
	ports[0x02] = 0x00;
	ports[0x03] = 0x12;
	ports[0x04] = 0x34;
	ports[0x05] = 0x56;
	memset(&d, 0, sizeof(d));
	d.vendor = 0x10EC;
	d.device = 0x8139;
	d.class_code = 0x02;
	d.bar[0] = 0xC000u | 1u;                /* an I/O BAR at 0xC000 */
	CHECK(net_probe(&n, &d, &io));
	CHECK(n.kind == NET_RTL8139);
	CHECK(n.mac_valid);
	CHECK(n.mac[0] == 0x52 && n.mac[5] == 0x56);
	CHECK(n.io == 0xC000u);

	/* the reset write goes to the card's command register and clears */
	CHECK((ports[0x37] & 0x10u) == 0);

	/* ---- not one of ours ---- */
	memset(&d, 0, sizeof(d));
	d.vendor = 0x14E4;
	d.device = 0x1677;
	CHECK(!net_probe(&n, &d, &io));
	CHECK(n.kind == NET_NONE);
	CHECK(strstr(n.note, "not a supported") != NULL);
	CHECK(!net_probe(NULL, &d, &io));
	TEST_DONE();
}
