/* SPDX-License-Identifier: Apache-2.0 */
#include "e1000.h"

bool e1000_reset(const struct e1000_io *io, unsigned poll_max)
{
	if (!io || !io->in32 || !io->out32 || poll_max == 0)
		return false;
	io->out32(io->ctx, E1000_CTRL, E1000_CTRL_RST);
	/* the bit clears itself when the card is done; a card that never answers costs poll_max */
	for (unsigned i = 0; i < poll_max; i++)
		if (!(io->in32(io->ctx, E1000_CTRL) & E1000_CTRL_RST))
			return true;
	return false;
}

bool e1000_mac_read(const struct e1000_io *io, uint8_t mac[6])
{
	if (!io || !io->in32 || !mac)
		return false;
	uint32_t lo = io->in32(io->ctx, E1000_RAL0);
	uint32_t hi = io->in32(io->ctx, E1000_RAH0);
	mac[0] = (uint8_t)lo;
	mac[1] = (uint8_t)(lo >> 8);
	mac[2] = (uint8_t)(lo >> 16);
	mac[3] = (uint8_t)(lo >> 24);
	mac[4] = (uint8_t)hi;
	mac[5] = (uint8_t)(hi >> 8);
	/* a card that answers all ones is not there, and a multicast address is not one to give a
	 * program: both are refused rather than used */
	if ((mac[0] & mac[1] & mac[2] & mac[3] & mac[4] & mac[5]) == 0xFF)
		return false;
	if (mac[0] & 0x01)
		return false;
	return true;
}

bool e1000_hw_init(const struct e1000_io *io, uint8_t mac[6], unsigned poll_max)
{
	if (!io || !mac)
		return false;
	if (!e1000_reset(io, poll_max))
		return false;
	if (!e1000_mac_read(io, mac))
		return false;
	/* address the card with the MAC it reports, and clear the multicast table array */
	uint32_t lo = (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) | ((uint32_t)mac[2] << 16) |
		      ((uint32_t)mac[3] << 24);
	uint32_t hi = (uint32_t)mac[4] | ((uint32_t)mac[5] << 8) | (1u << 31);   /* address valid */
	io->out32(io->ctx, E1000_RAL0, lo);
	io->out32(io->ctx, E1000_RAH0, hi);
	io->out32(io->ctx, E1000_TCTL, E1000_TCTL_VAL);
	io->out32(io->ctx, E1000_TIPG, E1000_TIPG_VAL);
	io->out32(io->ctx, E1000_RCTL, E1000_RCTL_VAL);
	io->out32(io->ctx, E1000_IMS, E1000_IMS_VAL);      /* receive and transmit-done */
	return true;
}

static void ring_write(struct e1000_ring *r, uint32_t off, uint32_t v)
{
	r->io->out32(r->io->ctx, off, v);
}

bool e1000_ring_init(struct e1000_ring *r, const struct e1000_io *io, struct e1000_desc *tx,
		     struct e1000_desc *rx, uint8_t *tx_buf, uint8_t *rx_buf)
{
	if (!r || !io || !io->in32 || !io->out32 || !tx || !rx || !tx_buf || !rx_buf)
		return false;
	r->io = io;
	r->tx = tx;
	r->rx = rx;
	r->tx_buf = tx_buf;
	r->rx_buf = rx_buf;
	r->tx_head = r->tx_tail = r->rx_head = 0;
	r->tx_free = E1000_RING_SLOTS;
	r->tx_done = r->rx_frames = r->tx_stall = 0;
	for (unsigned i = 0; i < E1000_RING_SLOTS; i++) {
		tx[i].addr = 0;
		tx[i].len = 0;
		tx[i].cmd = 0;
		tx[i].status = 0;                    /* nothing outstanding, so the card owns none */
		tx[i].cso = tx[i].css = 0;
		tx[i].special = 0;
		rx[i].addr = (uint64_t)(uintptr_t)(rx_buf + (size_t)i * E1000_FRAME_MAX);
		rx[i].len = 0;
		rx[i].cmd = 0;
		rx[i].status = 0;                     /* the card owns it */
		rx[i].cso = rx[i].css = 0;
		rx[i].special = 0;
	}
	/* hand the card every slot but the one behind the tail, which is the ring's one empty slot */
	ring_write(r, E1000_RDT, E1000_RING_SLOTS - 1);
	return true;
}

bool e1000_ring_from(struct e1000_ring *r, const struct e1000_io *io, uint8_t *block, size_t len)
{
	if (!r || !block || len < E1000_RING_BYTES)
		return false;
	/* descriptors at the start of the block, each 16 bytes and so already aligned */
	struct e1000_desc *tx = (struct e1000_desc *)(void *)block;
	struct e1000_desc *rx = tx + E1000_RING_SLOTS;
	uint8_t *txb = (uint8_t *)(void *)(rx + E1000_RING_SLOTS);
	uint8_t *rxb = txb + (size_t)E1000_RING_SLOTS * E1000_FRAME_MAX;
	return e1000_ring_init(r, io, tx, rx, txb, rxb);
}

unsigned e1000_reap(struct e1000_ring *r)
{
	unsigned n = 0;
	while (r->tx[r->tx_head].status & E1000_TXD_STAT_DD) {
		r->tx[r->tx_head].status = 0;         /* ours again, ready to be refilled */
		r->tx_head = (r->tx_head + 1) % E1000_RING_SLOTS;
		r->tx_free++;
		n++;
		if (n > E1000_RING_SLOTS)
			break;                        /* a card that claims everything: stop */
	}
	r->tx_done += n;
	return n;
}

bool e1000_send(struct e1000_ring *r, const uint8_t *frame, size_t len)
{
	if (!r || !frame || len == 0 || len > E1000_FRAME_MAX)
		return false;
	/* Reclaim every slot the card has finished with before deciding the ring is full: without
	 * this the ring fills once and never sends again, which is what a long ping looked like. */
	(void)e1000_reap(r);
	if (r->tx_free == 0) {
		/* every slot is still the card's: refuse rather than overwrite a frame it is reading */
		r->tx_stall++;
		return false;
	}
	uint8_t *buf = r->tx_buf + (size_t)r->tx_tail * E1000_FRAME_MAX;
	for (size_t i = 0; i < len; i++)
		buf[i] = frame[i];
	struct e1000_desc *d = &r->tx[r->tx_tail];
	d->addr = (uint64_t)(uintptr_t)buf;
	d->len = (uint16_t)len;
	d->cmd = E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS;
	d->status = 0;                               /* the card owns it now */
	uint32_t tail = (r->tx_tail + 1) % E1000_RING_SLOTS;
	r->tx_tail = tail;
	r->tx_free--;
	ring_write(r, E1000_TDT, tail);              /* this write is what tells the card */
	return true;
}

size_t e1000_recv(struct e1000_ring *r, uint8_t *out, size_t cap)
{
	if (!r || !out)
		return 0;
	struct e1000_desc *d = &r->rx[r->rx_head];
	if (!(d->status & E1000_RXD_STAT_DD))
		return 0;                            /* nothing finished */
	size_t len = d->len;
	if (len > cap)
		len = cap;
	const uint8_t *src = r->rx_buf + (size_t)r->rx_head * E1000_FRAME_MAX;
	for (size_t i = 0; i < len; i++)
		out[i] = src[i];
	/* give the slot back to the card: clear ownership, then advance the tail past it */
	d->status = 0;
	d->len = 0;
	uint32_t slot = r->rx_head;
	r->rx_head = (r->rx_head + 1) % E1000_RING_SLOTS;
	ring_write(r, E1000_RDT, slot);
	r->rx_frames++;
	return len;
}

void e1000_intr_mask(struct e1000_ring *r, bool on)
{
	if (!r || !r->io || !r->io->out32)
		return;
	if (on)
		r->io->out32(r->io->ctx, E1000_IMS, E1000_IMS_VAL);
	else
		r->io->out32(r->io->ctx, E1000_IMC, 0xFFFFFFFFu);
}

uint32_t e1000_intr_ack(struct e1000_ring *r)
{
	if (!r || !r->io || !r->io->in32 || !r->io->out32)
		return 0;
	uint32_t cause = r->io->in32(r->io->ctx, E1000_ICR);
	if (cause)
		r->io->out32(r->io->ctx, E1000_ICR, cause);   /* write-one-to-clear */
	return cause;
}

unsigned e1000_irq(struct e1000_ring *r, size_t (*deliver)(void *ctx, const uint8_t *frame,
							   size_t len), void *ctx)
{
	if (!r || !r->io)
		return 0;
	uint32_t icr = r->io->in32(r->io->ctx, E1000_ICR);
	if (!icr)
		return 0;                    /* shared interrupt line, not ours */
	unsigned n = 0;
	if (icr & E1000_ICR_RXT0) {
		uint8_t frame[E1000_FRAME_MAX];
		size_t len;
		while ((len = e1000_recv(r, frame, sizeof(frame))) != 0) {
			if (deliver)
				deliver(ctx, frame, len);
			n++;
			if (n >= E1000_RING_SLOTS)
				break;       /* one interrupt cannot empty a ring twice over */
		}
	}
	if (icr & E1000_ICR_TXDW)
		e1000_reap(r);
	/* writing the bits back is how the 8254x acknowledges them */
	r->io->out32(r->io->ctx, E1000_ICR, icr);
	return n;
}

static bool link_send(void *ctx, const uint8_t *frame, size_t len)
{
	return e1000_send((struct e1000_ring *)ctx, frame, len);
}

static size_t link_recv(void *ctx, uint8_t *buf, size_t cap)
{
	return e1000_recv((struct e1000_ring *)ctx, buf, cap);
}

void e1000_link(struct e1000_ring *r, struct net_link *out)
{
	if (!out)
		return;
	out->send = r ? link_send : NULL;
	out->recv = r ? link_recv : NULL;
	out->ctx = r;
}
