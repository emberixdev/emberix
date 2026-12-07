/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Network drivers: the two cards QEMU emulates by default.
 *
 * The Intel 82540EM ("e1000") and the Realtek 8139 are the pair every VM image carries, so they
 * are the pair worth writing first. What is here is the part that belongs to a driver and can be
 * checked without a network stack: find the card, reset it, read its MAC address, note whether
 * the link is up. The registers are from the public datasheets (Intel 8254x and Realtek 8139C),
 * and every wait is bounded, so a card that never answers costs a fixed number of reads.
 *
 * What is not here, and is said plainly: a packet path. There is no transmit or receive ring, no
 * interrupt handler, and no protocol stack above it, so nothing in this build sends or receives
 * a packet. A driver that claims to work without those would be lying, and the log line for
 * these cards says "MAC read, no packet path yet" for exactly that reason.
 */
#ifndef DRIVERS_NET_H
#define DRIVERS_NET_H

#include <emberix/types.h>
#include "../core/pci.h"
#include "netstack.h"

#define NET_NAME_MAX 20

/* The port pair the 8139 needs. A host test puts a fake card behind it; the e1000 path is memory
 * mapped, so a test passes the address of a fake register block as the BAR instead. */
struct net_io {
	uint8_t (*in8)(void *ctx, uint16_t port);
	void (*out8)(void *ctx, uint16_t port, uint8_t value);
	/* The e1000's registers, at a BAR base plus an offset. Through a function so a host test
	 * can answer for a fake card: on a 64-bit host a real register block's address does not
	 * fit in the 32-bit BAR the card reports. */
	uint32_t (*mmio_in32)(void *ctx, uint32_t addr);
	void (*mmio_out32)(void *ctx, uint32_t addr, uint32_t value);
	void *ctx;
};

enum net_kind { NET_NONE = 0, NET_E1000, NET_RTL8139 };

struct net_device {
	enum net_kind kind;
	char name[NET_NAME_MAX + 1];
	uint8_t mac[6];
	bool mac_valid;
	bool bus_master;   /* the PCI command register lets the card DMA */
	bool link_up;
	uint32_t mmio;          /* the memory BAR (e1000), 0 when unused */
	uint16_t io;            /* the I/O BAR (rtl8139), 0 when unused */
	unsigned reset_ms;      /* how many polls the reset took, for the log */
	uint8_t irq_line;       /* the interrupt line the card reports in its PCI config byte */
	char note[48];          /* the honest one-liner the shell shows */
};

/* Finds, resets and reads the card. False when this is not one of the two, or when the card did
 * not come back from reset; `n->note` then says which. */
bool net_probe(struct net_device *n, const struct pci_device *d, const struct net_io *io);

/* Bring the card's packet path up after a successful probe: hardware init, then the ring, then
 * the ring's base and length registers. False with the reason in net_note(). Receive is polled:
 * the interrupt vector is a later step, and a polled ring is enough for a ping. */
bool net_start(struct net_device *n);
/* The link to send on, or NULL when no card was started. */
const struct net_link *net_active_link(void);
/* The receive interrupt vector. It is off by default and only `net irq on` turns it on: the
 * delivered poll path is what `ping` uses, and an unproven vector is the one thing that could
 * take a boot down. Turning it on arms the card's mask and unmasks the card's PCI line on the
 * 8259; the handler acknowledges the card and counts the interrupt, and the ring is still drained
 * by the poll path, so a frame cannot be lost between the two. */
#define NET_IRQ_VECTOR 0x2Bu

bool net_irq_enabled(void);
const char *net_irq_note(void);
/* The line the card reported, 0 when no card is up. */
unsigned net_irq_line(void);
/* How many times the vector fired since it was turned on. */
unsigned net_irq_events(void);
/* Route the card's line to NET_IRQ_VECTOR (`on`) or mask it again (`off`). False with the reason
 * in net_irq_note(): no card up, or a line the card did not report. */
bool net_irq_switch(unsigned line, bool on);
/* Called from the interrupt dispatcher for NET_IRQ_VECTOR. */
void net_irq_handle(void);

/* The address this machine uses: the lease once DHCP has answered, and the fixed 10.0.2.15 until
 * then. One place, so no caller can keep using a number the lease has replaced. */
uint32_t net_my_ip(void);
void net_set_my_ip(uint32_t ip);

/* What the last net_start() decided, in words the shell can print as it stands. */
const char *net_note(void);
/* What the card has actually done, for a log line that cannot hide a silent failure: link state,
 * frames the driver handed it, descriptors it gave back, frames it delivered, sends refused
 * because every slot was still the card's. False when no card is up. */
struct net_card_state {
	bool link_up;
	uint32_t tx_done, rx_frames, tx_stall, tx_free, rx_head;
	uint32_t tdh, tdt, rdh, rdt;   /* the card's own head/tail, read back from the registers */
	uint32_t tctl, rctl;      /* the control registers as they read back */
	uint32_t tdbal, tdbah, tdlen, rdbal, rdlen;   /* the ring bases and lengths, read back */
	uint32_t tx_ring_va, rx_ring_va;              /* where the driver's own rings live */
	uint8_t txd0[16];         /* the first transmit descriptor's bytes, as the card would read it */
	uint8_t rxd0[16];         /* the first receive descriptor's bytes, and the buffer it points at */
	uint8_t rxb0[16];
};
bool net_card_state(struct net_card_state *s);
/* The scratch page armed as a receive ring before the real one, for the latch probe. */
const uint8_t *net_dummy_page(void);

/* The name of the card that started ("e1000", "rtl8139"), or "none" when no card is up. */
const char *net_card_name(void);
const struct net_io *net_hardware_io(void);
#endif
