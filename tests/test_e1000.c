/* SPDX-License-Identifier: Apache-2.0
 * The e1000 descriptor rings, driven against a fake MMIO window: no card, no PCI, but every
 * register write and every descriptor flag goes through the same code the driver runs.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "harness.h"
#include "../kernel/drivers/e1000.h"

static uint32_t regs[0x8000 / 4];
static unsigned writes, last_off;
static uint32_t last_val;
static bool reset_stuck;      /* a card that never comes out of reset */

static uint32_t fake_in32(void *ctx, uint32_t off)
{
	(void)ctx;
	return regs[off / 4];
}
static void fake_out32(void *ctx, uint32_t off, uint32_t v)
{
	(void)ctx;
	if (off == E1000_ICR)
		regs[off / 4] &= ~v;         /* write-one-to-clear, the way the card behaves */
	else if (off == E1000_CTRL && (v & E1000_CTRL_RST_BIT))
		regs[off / 4] = reset_stuck ? v : 0;   /* reset completes at once, unless stuck */
	else
		regs[off / 4] = v;
	writes++;
	last_off = off;
	last_val = v;
}
static const struct e1000_io fake = { fake_in32, fake_out32, NULL };

static struct e1000_desc txs[E1000_RING_SLOTS], rxs[E1000_RING_SLOTS];
static uint8_t txb[E1000_RING_SLOTS * E1000_FRAME_MAX];
static uint8_t rxb[E1000_RING_SLOTS * E1000_FRAME_MAX];
static struct e1000_ring ring;

static unsigned delivered;
static size_t sink(void *ctx, const uint8_t *frame, size_t len)
{
	(void)ctx;
	(void)frame;
	delivered++;
	return len;
}

static void reset(void)
{
	memset(regs, 0, sizeof(regs));
	writes = last_off = last_val = 0;
	delivered = 0;
	reset_stuck = false;
	CHECK(e1000_ring_init(&ring, &fake, txs, rxs, txb, rxb));
}

int main(void)
{
	/* a null anything is refused rather than half set up */
	CHECK(!e1000_ring_init(NULL, &fake, txs, rxs, txb, rxb));
	CHECK(!e1000_ring_init(&ring, NULL, txs, rxs, txb, rxb));
	CHECK(!e1000_ring_init(&ring, &fake, NULL, rxs, txb, rxb));

	reset();
	/* the card is given every receive slot but the one behind the tail, and every slot points at
	 * its own buffer */
	CHECK(writes == 1 && last_off == E1000_RDT && last_val == E1000_RING_SLOTS - 1);
	for (unsigned i = 0; i < E1000_RING_SLOTS; i++) {
		CHECK(rxs[i].addr == (uint64_t)(uintptr_t)(rxb + (size_t)i * E1000_FRAME_MAX));
		CHECK(rxs[i].status == 0);
	}

	/* transmit: the frame lands in the slot's buffer, the descriptor says end-of-packet, the
	 * interrupt-on-done and the checksum offload, and the tail register moves the card's view */
	uint8_t frame[60];
	for (unsigned i = 0; i < sizeof(frame); i++)
		frame[i] = (uint8_t)i;
	CHECK(e1000_send(&ring, frame, sizeof(frame)));
	CHECK(ring.tx[0].len == 60);
	CHECK(ring.tx[0].cmd == (E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS));
	CHECK(ring.tx[0].status == 0);
	CHECK(memcmp(txb, frame, sizeof(frame)) == 0);
	CHECK(last_off == E1000_TDT && last_val == 1);
	CHECK(!e1000_send(&ring, frame, 0));                    /* no frame */
	CHECK(!e1000_send(&ring, frame, E1000_FRAME_MAX + 1));   /* too long for a slot */

	/* the card finishes it: reaping takes the slot back exactly once */
	ring.tx[0].status = E1000_TXD_STAT_DD;
	CHECK(e1000_reap(&ring) == 1);
	CHECK(ring.tx_head == 1);
	CHECK(ring.tx_done == 1);
	CHECK(e1000_reap(&ring) == 0);

	/* a full ring refuses and says why instead of overwriting a frame the card still owns */
	reset();
	for (unsigned i = 0; i < E1000_RING_SLOTS; i++)
		CHECK(e1000_send(&ring, frame, sizeof(frame)));   /* every slot the card does not own */
	CHECK(!e1000_send(&ring, frame, sizeof(frame)));
	CHECK(ring.tx_stall == 1);
	/* ...and it accepts again once the card has finished the oldest one */
	ring.tx[0].status = E1000_TXD_STAT_DD;
	CHECK(e1000_reap(&ring) == 1);
	CHECK(e1000_send(&ring, frame, sizeof(frame)));

	/* receive: nothing finished means 0, and a finished slot is copied out and handed back */
	reset();
	uint8_t got[E1000_FRAME_MAX];
	CHECK(e1000_recv(&ring, got, sizeof(got)) == 0);
	for (unsigned i = 0; i < 42; i++)
		rxb[i] = (uint8_t)(0xA0 + i);
	rxs[0].status = E1000_RXD_STAT_DD | E1000_RXD_STAT_EOP;
	rxs[0].len = 42;
	CHECK(e1000_recv(&ring, got, sizeof(got)) == 42);
	CHECK(memcmp(got, rxb, 42) == 0);
	CHECK(ring.rx_head == 1);
	CHECK(last_off == E1000_RDT && last_val == 0);          /* slot 0 given back to the card */
	CHECK(rxs[0].status == 0);
	CHECK(e1000_recv(&ring, got, sizeof(got)) == 0);

	/* the interrupt mask, and the acknowledge that deasserts the line */
	e1000_intr_mask(&ring, true);
	CHECK(last_off == E1000_IMS && last_val == E1000_IMS_VAL);
	e1000_intr_mask(&ring, false);
	CHECK(last_off == E1000_IMC && last_val == 0xFFFFFFFFu);
	regs[E1000_ICR / 4] = E1000_ICR_RXT0;
	CHECK(e1000_intr_ack(&ring) == E1000_ICR_RXT0);
	CHECK(regs[E1000_ICR / 4] == 0);              /* write-one-to-clear did clear it */
	CHECK(e1000_intr_ack(&ring) == 0);

	/* the interrupt: a shared line that is not ours returns 0 and acknowledges nothing, a receive
	 * interrupt drains every finished slot into the sink and writes ICR back */
	reset();
	delivered = 0;
	writes = 0;
	CHECK(e1000_irq(&ring, sink, NULL) == 0);
	CHECK(writes == 0);
	for (unsigned k = 0; k < 3; k++) {
		rxs[k].status = E1000_RXD_STAT_DD | E1000_RXD_STAT_EOP;
		rxs[k].len = 64;
	}
	regs[E1000_ICR / 4] = E1000_ICR_RXT0;
	CHECK(e1000_irq(&ring, sink, NULL) == 3);
	CHECK(delivered == 3);
	CHECK(ring.rx_head == 3);
	CHECK(regs[E1000_ICR / 4] == 0);                        /* acknowledged by writing it back */

	/* the netstack seam carries a frame both ways */
	reset();
	struct net_link link;
	e1000_link(&ring, &link);
	CHECK(link.send && link.recv && link.ctx == &ring);
	CHECK(link.send(link.ctx, frame, sizeof(frame)));
	rxs[0].status = E1000_RXD_STAT_DD | E1000_RXD_STAT_EOP;
	rxs[0].len = 60;
	CHECK(link.recv(link.ctx, got, sizeof(got)) == 60);
	e1000_link(NULL, &link);
	CHECK(link.send == NULL && link.recv == NULL);

	/* ---- bring-up over the same fake window ---- */
	reset();
	/* a card that never clears its reset bit is refused, and costs exactly poll_max reads */
	reset();
	reset_stuck = true;
	writes = 0;
	CHECK(!e1000_reset(&fake, 5));
	CHECK(writes == 1);                         /* one write, five reads: bounded, not a spin */
	/* a card that comes out of reset at once is accepted */
	reset();
	writes = 0;
	CHECK(e1000_reset(&fake, 5));
	CHECK(writes == 1);
	CHECK(regs[E1000_CTRL / 4] == 0);

	/* MAC out of RAL0/RAH0, in the order the datasheet packs it */
	reset();
	regs[E1000_RAL0 / 4] = 0x33221100u;          /* 00:11:22:33 */
	regs[E1000_RAH0 / 4] = 0x00005544u;          /* 44:55 */
	uint8_t mac[6];
	CHECK(e1000_mac_read(&fake, mac));
	CHECK(mac[0] == 0x00 && mac[1] == 0x11 && mac[2] == 0x22 && mac[3] == 0x33 &&
	      mac[4] == 0x44 && mac[5] == 0x55);
	regs[E1000_RAL0 / 4] = 0xFFFFFFFFu;          /* a card that answers all ones is not there */
	regs[E1000_RAH0 / 4] = 0x0000FFFFu;
	CHECK(!e1000_mac_read(&fake, mac));
	regs[E1000_RAL0 / 4] = 0x33221101u;          /* multicast: refused */
	regs[E1000_RAH0 / 4] = 0x00005544u;
	CHECK(!e1000_mac_read(&fake, mac));

	/* the whole sequence: reset, MAC, address registers, TCTL, TIPG, RCTL, IMS - in that order */
	reset();
	regs[E1000_RAL0 / 4] = 0x33221100u;
	regs[E1000_RAH0 / 4] = 0x00005544u;
	regs[E1000_CTRL / 4] = 0;                    /* comes out of reset at once */
	CHECK(e1000_hw_init(&fake, mac, 100));
	CHECK(mac[0] == 0x00 && mac[5] == 0x55);
	CHECK(regs[E1000_RAL0 / 4] == 0x33221100u);
	CHECK(regs[E1000_RAH0 / 4] == (0x00005544u | (1u << 31)));   /* address valid */
	CHECK(regs[E1000_TCTL / 4] == E1000_TCTL_VAL);
	CHECK(regs[E1000_TIPG / 4] == E1000_TIPG_VAL);
	CHECK(regs[E1000_RCTL / 4] == E1000_RCTL_VAL);
	CHECK(regs[E1000_IMS / 4] == E1000_IMS_VAL);
	CHECK(regs[E1000_RCTL / 4] & E1000_RCTL_EN);           /* the receiver is on */
	CHECK(regs[E1000_TCTL / 4] & E1000_TCTL_EN);           /* and so is the transmitter */

	/* and the failure path: no MAC, so nothing is programmed at all */
	reset();
	regs[E1000_RAL0 / 4] = 0xFFFFFFFFu;
	regs[E1000_RAH0 / 4] = 0x0000FFFFu;
	CHECK(!e1000_hw_init(&fake, mac, 100));
	CHECK(regs[E1000_TCTL / 4] == 0 && regs[E1000_RCTL / 4] == 0);

	/* ---- one block of kernel memory, carved into a ring ---- */
	{
		static uint8_t block[E1000_RING_BYTES];
		reset();
		writes = 0;
		CHECK(!e1000_ring_from(&ring, &fake, block, E1000_RING_BYTES - 1));   /* too small */
		CHECK(e1000_ring_from(&ring, &fake, block, sizeof(block)));
		/* descriptors at the front, 16 bytes each, then the frames; nothing overlaps and every
		 * receive slot points inside the block */
		CHECK((uint8_t *)(void *)ring.tx == block);
		CHECK((uint8_t *)(void *)ring.rx == block + E1000_RING_SLOTS * 16);
		CHECK(ring.tx_buf == block + 2 * E1000_RING_SLOTS * 16);
		CHECK(ring.rx_buf == ring.tx_buf + (size_t)E1000_RING_SLOTS * E1000_FRAME_MAX);
		CHECK((uint8_t *)(void *)(ring.rx_buf +
					  (size_t)(E1000_RING_SLOTS - 1) * E1000_FRAME_MAX +
					  E1000_FRAME_MAX) == block + sizeof(block));
		for (unsigned i = 0; i < E1000_RING_SLOTS; i++) {
			uint64_t a = ring.rx[i].addr;   /* the descriptors live in the block now */
			CHECK(a >= (uint64_t)(uintptr_t)block);
			CHECK(a + E1000_FRAME_MAX <= (uint64_t)(uintptr_t)(block + sizeof(block)));
		}
		/* and it works: a frame in, the same frame out through the link */
		struct net_link link;
		e1000_link(&ring, &link);
		uint8_t f2[64];
		for (unsigned i = 0; i < sizeof(f2); i++)
			f2[i] = (uint8_t)(i ^ 0x5A);
		CHECK(link.send(link.ctx, f2, sizeof(f2)));
		CHECK(memcmp(ring.tx_buf, f2, sizeof(f2)) == 0);
		for (unsigned i = 0; i < sizeof(f2); i++)
			ring.rx_buf[i] = f2[i];
		ring.rx[0].status = E1000_RXD_STAT_DD | E1000_RXD_STAT_EOP;
		ring.rx[0].len = sizeof(f2);
		uint8_t back[E1000_FRAME_MAX];
		CHECK(link.recv(link.ctx, back, sizeof(back)) == sizeof(f2));
		CHECK(memcmp(back, f2, sizeof(f2)) == 0);
	}

	TEST_DONE();
}
