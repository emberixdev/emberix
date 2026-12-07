/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "net.h"
#include "e1000.h"
#include "rtl8139.h"

/* Intel 8254x registers, from the public datasheet. */
#define E1000_CTRL   0x0000u
#define E1000_STATUS 0x0008u
#define E1000_RAL0   0x5400u
#define E1000_RAH0   0x5404u
#define E1000_CTRL_RST (1u << 26)

/* Realtek 8139 registers. */
#define RTL_IDR0  0x00u
#define RTL_CMD   0x37u
#define RTL_CMD_RESET 0x10u

/* Every wait in this file is bounded by this many reads: a card that never answers costs this
 * much and no more, which is the rule the whole driver layer follows. */
#define NET_POLL_MAX 200000u

static uint8_t hw_in8(void *ctx, uint16_t port)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	return 0xFFu;
#else
	return inb(port);
#endif
}

static void hw_out8(void *ctx, uint16_t port, uint8_t value)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	(void)value;
#else
	outb(port, value);
#endif
}

static uint32_t hw_mmio_in32(void *ctx, uint32_t addr)
{
	(void)ctx;
	return *(volatile uint32_t *)(uintptr_t)addr;
}

static void hw_mmio_out32(void *ctx, uint32_t addr, uint32_t value)
{
	(void)ctx;
	*(volatile uint32_t *)(uintptr_t)addr = value;
}

#ifndef HOST_TEST
/* The 8139's port access. A host build has no card, so these exist only where they are used. */
static uint16_t hw_in16(void *ctx, uint16_t port)
{
	(void)ctx;
	return inw(port);
}

static void hw_out16(void *ctx, uint16_t port, uint16_t value)
{
	(void)ctx;
	outw(port, value);
}

static uint32_t hw_in32(void *ctx, uint16_t port)
{
	(void)ctx;
	return inl(port);
}

static void hw_out32(void *ctx, uint16_t port, uint32_t value)
{
	(void)ctx;
	outl(port, value);
}
#endif

static const struct net_io hardware = { hw_in8, hw_out8, hw_mmio_in32, hw_mmio_out32, NULL };

const struct net_io *net_hardware_io(void)
{
	return &hardware;
}



#ifndef HOST_TEST
/* The card's packet path. The ring lives in one block of kernel memory the card reads and writes
 * by physical address, so it is static, aligned, and never moved. Receive is polled - the
 * interrupt vector is a later step - and a ping's poll loop drains it. */
static uint8_t net_ring_block[E1000_RING_BYTES] __attribute__((aligned(16)));
static uint8_t net_dummy_ring[512] __attribute__((aligned(16)));
static struct e1000_ring net_ring;
static struct net_link net_link_hw;
static bool net_link_ready;
/* the Realtek 8139: the same seam, its own buffers */
static uint8_t rtl_rx[RTL_RX_BYTES] __attribute__((aligned(16)));
static uint8_t rtl_tx[RTL_TX_BYTES] __attribute__((aligned(16)));
static struct rtl8139_dev rtl_dev;
static struct net_link net_link_rtl;
static bool rtl_ready;
static uint32_t net_base;
static char net_why[64] = "no network card was found";
static struct net_device *net_dev;
static bool irq_on;
static unsigned irq_events;
static uint32_t irq_last_cause;
static char irq_why[96] = "the receive vector is off (default): receive is polled";

static uint32_t e1000_in32(void *ctx, uint32_t off)
{
	(void)ctx;
	const struct net_io *io = net_hardware_io();
	return io->mmio_in32(io->ctx, net_base + off);
}

static void e1000_out32(void *ctx, uint32_t off, uint32_t value)
{
	(void)ctx;
	const struct net_io *io = net_hardware_io();
	io->mmio_out32(io->ctx, net_base + off, value);
}

static const struct e1000_io net_e1000_io = { e1000_in32, e1000_out32, NULL };

static const struct rtl8139_io net_rtl_io = { hw_in8, hw_out8, hw_in16, hw_out16, hw_in32, hw_out32,
					      NULL };
#endif

const struct net_link *net_active_link(void)
{
#ifndef HOST_TEST
	if (net_link_ready)
		return &net_link_hw;
	if (rtl_ready)
		return &net_link_rtl;
#endif
	return NULL;
}

const char *net_card_name(void)
{
#ifndef HOST_TEST
	if (net_link_ready || rtl_ready)
		return (net_dev && net_dev->name[0]) ? net_dev->name
						     : (net_link_ready ? "e1000" : "rtl8139");
#endif
	return "none";
}

const char *net_note(void)
{
#ifndef HOST_TEST
	return net_why;
#else
	return "no network card: a host build has no card behind the driver";
#endif
}

const uint8_t *net_dummy_page(void)
{
#ifdef HOST_TEST
	return 0;               /* a host build has no card and no scratch page */
#else
	return net_dummy_ring;
#endif
}

static uint32_t net_ip = 0x0A00020Fu;    /* 10.0.2.15: the fixed address until a lease arrives */

uint32_t net_my_ip(void)
{
	return net_ip;
}

void net_set_my_ip(uint32_t ip)
{
	if (ip)
		net_ip = ip;
}

bool net_card_state(struct net_card_state *s)
{
	if (!s)
		return false;
	memset(s, 0, sizeof(*s));
#ifndef HOST_TEST
	if (net_link_ready) {
		uint32_t st = net_e1000_io.in32(net_e1000_io.ctx, E1000_STATUS);
		s->link_up = (st & E1000_STATUS_LU) != 0;
		s->tx_done = net_ring.tx_done;
		s->rx_frames = net_ring.rx_frames;
		s->tx_stall = net_ring.tx_stall;
		s->tx_free = net_ring.tx_free;
		s->rx_head = net_ring.rx_head;
		s->tdh = net_e1000_io.in32(net_e1000_io.ctx, E1000_TDH);
		s->tdt = net_e1000_io.in32(net_e1000_io.ctx, E1000_TDT);
		s->rdh = net_e1000_io.in32(net_e1000_io.ctx, E1000_RDH);
		s->rdt = net_e1000_io.in32(net_e1000_io.ctx, E1000_RDT);
		s->tctl = net_e1000_io.in32(net_e1000_io.ctx, E1000_TCTL);
		s->tdbal = net_e1000_io.in32(net_e1000_io.ctx, E1000_TDBAL);
		s->tdbah = net_e1000_io.in32(net_e1000_io.ctx, E1000_TDBAH);
		s->tdlen = net_e1000_io.in32(net_e1000_io.ctx, E1000_TDLEN);
		s->rdbal = net_e1000_io.in32(net_e1000_io.ctx, E1000_RDBAL);
		s->rdlen = net_e1000_io.in32(net_e1000_io.ctx, E1000_RDLEN);
		s->tx_ring_va = (uint32_t)(uintptr_t)net_ring.tx;
		s->rx_ring_va = (uint32_t)(uintptr_t)net_ring.rx;
		s->rctl = net_e1000_io.in32(net_e1000_io.ctx, E1000_RCTL);
		for (unsigned i = 0; i < 16; i++) {
			((uint8_t *)s->txd0)[i] = ((const uint8_t *)(const void *)net_ring.tx)[i];
			((uint8_t *)s->rxd0)[i] = ((const uint8_t *)(const void *)net_ring.rx)[i];
			((uint8_t *)s->rxb0)[i] = net_ring.rx_buf[i];
		}
		return true;
	}
#endif
	return false;
}

bool net_start(struct net_device *n)
{
#ifndef HOST_TEST
	if (!n) {
		ksnprintf(net_why, sizeof(net_why), "no network card to start");
		return false;
	}
	if (n->kind == NET_RTL8139) {
		/* the Realtek path: PIO, its own rings, the same two-function seam */
		if (!n->io) {
			ksnprintf(net_why, sizeof(net_why), "the card reported no I/O BAR");
			return false;
		}
		rtl_ready = false;
		if (!rtl8139_init(&rtl_dev, &net_rtl_io, n->io, rtl_rx, rtl_tx, 200000u)) {
			ksnprintf(net_why, sizeof(net_why),
				  "the card did not take its ring addresses");
			return false;
		}
		rtl8139_link(&rtl_dev, &net_link_rtl);
		rtl_ready = true;
		net_dev = n;
		ksnprintf(net_why, sizeof(net_why),
			  "rtl8139 ready: %02x:%02x:%02x:%02x:%02x:%02x", n->mac[0], n->mac[1],
			  n->mac[2], n->mac[3], n->mac[4], n->mac[5]);
		return true;
	}
	if (n->kind != NET_E1000) {
		ksnprintf(net_why, sizeof(net_why), "no e1000 card to start");
		return false;
	}
	if (!n->mmio) {
		ksnprintf(net_why, sizeof(net_why), "the card reported no memory BAR");
		return false;
	}
	const struct net_io *io = net_hardware_io();
	if (!io || !io->mmio_in32 || !io->mmio_out32) {
		ksnprintf(net_why, sizeof(net_why), "no way to reach the card's registers");
		return false;
	}
	net_base = n->mmio;
	net_dev = n;
	net_link_ready = false;
	uint8_t mac[6];
	if (!e1000_hw_init(&net_e1000_io, mac, 200000u)) {
		ksnprintf(net_why, sizeof(net_why), "the card did not come out of reset or has no MAC");
		return false;
	}
	if (!e1000_ring_from(&net_ring, &net_e1000_io, net_ring_block, sizeof(net_ring_block))) {
		ksnprintf(net_why, sizeof(net_why), "the ring buffer is too small");
		return false;
	}
	/* tell the card where the two rings are and how long they are */
	net_e1000_io.out32(net_e1000_io.ctx, E1000_TDBAL, (uint32_t)(uintptr_t)net_ring.tx);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_TDBAH, 0);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_TDLEN, E1000_RING_SLOTS * 16u);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_TDH, 0);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_TDT, 0);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_RDBAL, (uint32_t)(uintptr_t)net_ring.rx);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_RDBAH, 0);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_RDLEN, E1000_RING_SLOTS * 16u);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_RDH, 0);
	/* Probe: arm a dummy page first, then the real ring. If the model keeps the first base it ever
	 * saw, the post lands in the dummy page and its 0xA5 fill changes. */
	{
		uint8_t *dummy = net_dummy_ring;
		for (unsigned i = 0; i < 512; i++)
			dummy[i] = 0xA5;
		net_e1000_io.out32(net_e1000_io.ctx, E1000_RDLEN, E1000_RING_SLOTS * 16u);
		net_e1000_io.out32(net_e1000_io.ctx, E1000_RDBAL,
				   (uint32_t)(uintptr_t)net_dummy_ring);
		net_e1000_io.out32(net_e1000_io.ctx, E1000_RDBAH, 0);
		net_e1000_io.out32(net_e1000_io.ctx, E1000_RDT, E1000_RING_SLOTS - 1);
	}
	/* The receive ring is armed last, and only now that the card can reach memory: a ring armed
	 * before the bus-master bit is set is a ring the card has never seen. RDLEN, RDBA, RDT. */
	net_e1000_io.out32(net_e1000_io.ctx, E1000_RDLEN, E1000_RING_SLOTS * 16u);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_RDBAL, (uint32_t)(uintptr_t)net_ring.rx);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_RDBAH, 0);
	net_e1000_io.out32(net_e1000_io.ctx, E1000_RDT, E1000_RING_SLOTS - 1);
	e1000_link(&net_ring, &net_link_hw);
	net_link_ready = true;
	for (unsigned i = 0; i < 6; i++)
		n->mac[i] = mac[i];
	n->mac_valid = true;
	ksnprintf(net_why, sizeof(net_why), "e1000 ready: %02x:%02x:%02x:%02x:%02x:%02x",
		  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	return true;
#else
	(void)n;
	return false;
#endif
}

bool net_irq_enabled(void)
{
#ifndef HOST_TEST
	return irq_on;
#else
	return false;
#endif
}

const char *net_irq_note(void)
{
#ifndef HOST_TEST
	return irq_why;
#else
	return "no network card: a host build has no interrupt line";
#endif
}

unsigned net_irq_line(void)
{
#ifndef HOST_TEST
	return net_dev ? net_dev->irq_line : 0;
#else
	return 0;
#endif
}

unsigned net_irq_events(void)
{
#ifndef HOST_TEST
	return irq_events;
#else
	return 0;
#endif
}

bool net_irq_switch(unsigned line, bool on)
{
#ifndef HOST_TEST
	if (!net_link_ready || !net_dev) {
		ksnprintf(irq_why, sizeof(irq_why),
			  rtl_ready ? "the receive vector is wired for the e1000; this card is polled only"
				    : "no network card is up");
		return false;
	}
	if (line < 1 || line > 15) {
		ksnprintf(irq_why, sizeof(irq_why),
			  "the card reported interrupt line %u, not a usable line", line);
		return false;
	}
	uint8_t mask = (uint8_t)(1u << (line & 7u));
	if (on) {
		/* the card's mask first, then the controller's: a frame that arrived between the two
		 * would otherwise be lost while both were closed */
		e1000_intr_mask(&net_ring, true);
		if (line < 8)
			outb(0x21, (uint8_t)(inb(0x21) & ~mask));
		else
			outb(0xA1, (uint8_t)(inb(0xA1) & ~mask));
		irq_on = true;
		irq_events = 0;
		ksnprintf(irq_why, sizeof(irq_why),
			  "receive interrupt on IRQ%u, vector 0x%02x; the poll path is still there",
			  line, NET_IRQ_VECTOR);
		return true;
	}
	if (line < 8)
		outb(0x21, (uint8_t)(inb(0x21) | mask));
	else
		outb(0xA1, (uint8_t)(inb(0xA1) | mask));
	e1000_intr_mask(&net_ring, false);
	irq_on = false;
	ksnprintf(irq_why, sizeof(irq_why), "receive interrupt off: receive is polled");
	return true;
#else
	(void)line;
	(void)on;
	return false;
#endif
}

void net_irq_handle(void)
{
#ifndef HOST_TEST
	if (!net_link_ready) {
		outb(0x20, 0x20);
		return;
	}
	/* acknowledge first: reading ICR is what deasserts the card's line, and a handler that
	 * did not do it would be re-entered forever */
	irq_last_cause = e1000_intr_ack(&net_ring);
	irq_events++;
	if (!irq_on) {
		outb(0x20, 0x20);
		return;
	}
	ksnprintf(irq_why, sizeof(irq_why),
		  "IRQ %u times, last cause 0x%08x; the poll path still drains the ring",
		  irq_events, irq_last_cause);
	outb(0x20, 0x20);                       /* end of interrupt, 8259 master */
#endif
}

bool net_probe(struct net_device *n, const struct pci_device *d, const struct net_io *io)
{
	if (!n || !d)
		return false;
	memset(n, 0, sizeof(*n));
	n->kind = NET_NONE;

	if (d->vendor == 0x8086u && d->device == 0x100Eu) {
		/* 82540EM: the card QEMU calls e1000 */
		n->kind = NET_E1000;
		ksnprintf(n->name, sizeof(n->name), "e1000");
		uint32_t base = pci_bar_mmio(d, 0);
		if (!base) {
			ksnprintf(n->note, sizeof(n->note), "no memory BAR; not initialised");
			return false;
		}
		if (!io || !io->mmio_in32 || !io->mmio_out32) {
			ksnprintf(n->note, sizeof(n->note), "no register access; not initialised");
			return false;
		}
#ifndef HOST_TEST
		/* the card must be allowed to touch memory before any ring address means anything */
		n->bus_master = pci_enable_bus_master(pci_hardware_io(), d);
#endif
		n->mmio = base;
		n->irq_line = d->irq;
		uint32_t ctrl = io->mmio_in32(io->ctx, base + E1000_CTRL);
		io->mmio_out32(io->ctx, base + E1000_CTRL, ctrl | E1000_CTRL_RST);
		unsigned spins = 0;
		while ((io->mmio_in32(io->ctx, base + E1000_CTRL) & E1000_CTRL_RST) &&
		       spins < NET_POLL_MAX)
			spins++;
		n->reset_ms = spins;
		if (spins >= NET_POLL_MAX) {
			ksnprintf(n->note, sizeof(n->note), "reset never completed");
			return false;
		}
		uint32_t ral = io->mmio_in32(io->ctx, base + E1000_RAL0);
		uint32_t rah = io->mmio_in32(io->ctx, base + E1000_RAH0);
		if (ral || (rah & 0xFFFFu)) {
			n->mac[0] = (uint8_t)(ral & 0xFFu);
			n->mac[1] = (uint8_t)((ral >> 8) & 0xFFu);
			n->mac[2] = (uint8_t)((ral >> 16) & 0xFFu);
			n->mac[3] = (uint8_t)((ral >> 24) & 0xFFu);
			n->mac[4] = (uint8_t)(rah & 0xFFu);
			n->mac[5] = (uint8_t)((rah >> 8) & 0xFFu);
			n->mac_valid = true;
		}
		n->link_up = (io->mmio_in32(io->ctx, base + E1000_STATUS) & 0x2u) != 0;
		ksnprintf(n->note, sizeof(n->note), "%s, packet path started by net_start",
			  n->mac_valid ? "MAC read" : "no MAC");
		return true;
	}

	if (d->vendor == 0x10ECu && d->device == 0x8139u) {
		n->kind = NET_RTL8139;
		ksnprintf(n->name, sizeof(n->name), "rtl8139");
		if (!pci_bar_is_io(d, 0)) {
			ksnprintf(n->note, sizeof(n->note), "no I/O BAR; not initialised");
			return false;
		}
		if (!io || !io->in8 || !io->out8) {
			ksnprintf(n->note, sizeof(n->note), "no port access; not initialised");
			return false;
		}
		uint16_t port = (uint16_t)(d->bar[0] & ~3u);
		n->io = port;
		n->irq_line = d->irq;
		io->out8(io->ctx, (uint16_t)(port + RTL_CMD), RTL_CMD_RESET);
		unsigned spins = 0;
		while ((io->in8(io->ctx, (uint16_t)(port + RTL_CMD)) & RTL_CMD_RESET) &&
		       spins < NET_POLL_MAX)
			spins++;
		n->reset_ms = spins;
		if (spins >= NET_POLL_MAX) {
			ksnprintf(n->note, sizeof(n->note), "reset never completed");
			return false;
		}
		bool any = false;
		for (unsigned i = 0; i < 6; i++) {
			n->mac[i] = io->in8(io->ctx, (uint16_t)(port + RTL_IDR0 + i));
			if (n->mac[i])
				any = true;
		}
		n->mac_valid = any;
		ksnprintf(n->note, sizeof(n->note), "%s, packet path started by net_start",
			  n->mac_valid ? "MAC read" : "no MAC");
		return true;
	}

	ksnprintf(n->note, sizeof(n->note), "not a supported network card");
	return false;
}
