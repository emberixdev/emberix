/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Realtek 8139 packet path behind kernel/drivers/rtl8139.h: one receive ring, four transmit
 * buffers, polled. Read the header first: it says what this is and what it is not.
 */
#include "rtl8139.h"
#ifdef HOST_TEST
#include <string.h>
#else
#include <kernel.h>
#endif

static uint16_t rd16(struct rtl8139_dev *d, uint16_t off)
{
	return d->io->in16(d->io->ctx, (uint16_t)(d->port + off));
}
static void wr16(struct rtl8139_dev *d, uint16_t off, uint16_t v)
{
	d->io->out16(d->io->ctx, (uint16_t)(d->port + off), v);
}
static uint32_t rd32(struct rtl8139_dev *d, uint16_t off)
{
	return d->io->in32(d->io->ctx, (uint16_t)(d->port + off));
}
static void wr32(struct rtl8139_dev *d, uint16_t off, uint32_t v)
{
	d->io->out32(d->io->ctx, (uint16_t)(d->port + off), v);
}
static void wr8(struct rtl8139_dev *d, uint16_t off, uint8_t v)
{
	d->io->out8(d->io->ctx, (uint16_t)(d->port + off), v);
}

bool rtl8139_init(struct rtl8139_dev *d, const struct rtl8139_io *io, uint16_t port, uint8_t *rx,
		  uint8_t *tx, unsigned poll_max)
{
	if (!d || !io || !io->in8 || !io->out8 || !io->in16 || !io->out16 || !io->in32 ||
	    !io->out32 || !rx || !tx)
		return false;
	memset(d, 0, sizeof(*d));
	d->io = io;
	d->port = port;
	d->rx = rx;
	d->tx = tx;
	d->poll_max = poll_max ? poll_max : 1u;
	d->rx_phys = (uint32_t)(uintptr_t)rx;
	for (unsigned i = 0; i < RTL_TX_SLOTS; i++)
		d->tx_phys[i] = (uint32_t)(uintptr_t)(tx + i * RTL_TX_SLOT);

	/* no interrupts: the mask stays closed and receive is polled, like the e1000 path */
	wr16(d, RTL_IMR, 0);
	wr16(d, RTL_ISR, 0xFFFFu);                 /* write-one-to-clear anything left over */
	wr32(d, RTL_RCR, RTL_RCR_VAL);
	wr32(d, RTL_TCR, RTL_TCR_VAL);
	wr32(d, RTL_RBSTART, d->rx_phys);
	d->capr = 0;
	wr16(d, RTL_CAPR, 0);
	wr8(d, RTL_CONFIG1, 0x00);                 /* no power-management wake, no VPD */
	wr8(d, RTL_CMD, RTL_CMD_RE | RTL_CMD_TE);  /* receiver and transmitter on */

	/* the ring address is a plain register: a card that does not give it back is not answering,
	 * and pretending otherwise would put every receive into nowhere */
	return rd32(d, RTL_RBSTART) == d->rx_phys;
}

bool rtl8139_send(struct rtl8139_dev *d, const uint8_t *frame, size_t len)
{
	if (!d || !d->io || !frame || len < 14 || len > RTL_TX_SLOT)
		return false;
	for (unsigned tries = 0; tries < RTL_TX_SLOTS; tries++) {
		unsigned slot = d->tx_next % RTL_TX_SLOTS;
		d->tx_next = (d->tx_next + 1u) % RTL_TX_SLOTS;
		uint16_t tsd_off = (uint16_t)(RTL_TSD0 + slot * 4u);
		if (rd32(d, tsd_off) & RTL_TSD_OWN)
			continue;                  /* the card still holds this buffer */
		memcpy(d->tx + slot * RTL_TX_SLOT, frame, len);
		wr32(d, (uint16_t)(RTL_TSAD0 + slot * 4u), d->tx_phys[slot]);
		wr32(d, tsd_off, (uint32_t)len);           /* writing the length starts the frame */
		for (unsigned spins = 0; spins < d->poll_max; spins++) {
			uint32_t v = rd32(d, tsd_off);
			if (v & RTL_TSD_OWN)
				continue;              /* still going */
			if (v & RTL_TSD_TOK) {
				d->tx_sent++;
				return true;
			}
			break;                         /* the card gave up on it: TUN, an abort */
		}
		d->tx_stall++;
		return false;
	}
	d->tx_stall++;                             /* every slot is still the card's */
	return false;
}

size_t rtl8139_recv(struct rtl8139_dev *d, uint8_t *out, size_t cap)
{
	if (!d || !d->io || !out)
		return 0;
	uint32_t capr = d->capr & (RTL_RX_RING - 1u);
	uint32_t cbr = (uint32_t)rd16(d, RTL_CBR) & (RTL_RX_RING - 1u);
	if (cbr == capr)
		return 0;                          /* nothing written since the last read */
	const uint8_t *hdr = d->rx + capr;         /* status (16 bits), length (16 bits) */
	uint16_t status = (uint16_t)(hdr[0] | ((uint16_t)hdr[1] << 8));
	uint16_t len = (uint16_t)(hdr[2] | ((uint16_t)hdr[3] << 8));
	uint32_t advance = (4u + (uint32_t)len + 3u) & ~3u;
	size_t got = 0;
	if (!(status & RTL_RX_ROK) || len < 14 || len > RTL_FRAME_MAX) {
		d->rx_dropped++;                   /* a bad or impossible packet: count it, skip it */
	} else if ((size_t)len <= cap) {
		/* a packet that crossed the 8 KiB boundary is whole here: the card wrote its tail
		 * into the slack that follows the ring */
		memcpy(out, hdr + 4, len);
		got = len;
		d->rx_frames++;
	} else {
		d->rx_dropped++;                   /* the caller's buffer is too small */
	}
	d->capr = (capr + advance) & (RTL_RX_RING - 1u);
	/* the datasheet's rule: the read pointer is published 16 bytes behind, rounded down to 4 */
	wr16(d, RTL_CAPR, (uint16_t)((d->capr - 16u) & 0xFFFCu));
	return got;
}

static bool link_send(void *ctx, const uint8_t *frame, size_t len)
{
	return rtl8139_send((struct rtl8139_dev *)ctx, frame, len);
}

static size_t link_recv(void *ctx, uint8_t *buf, size_t cap)
{
	return rtl8139_recv((struct rtl8139_dev *)ctx, buf, cap);
}

void rtl8139_link(struct rtl8139_dev *d, struct net_link *out)
{
	if (!out)
		return;
	out->send = d ? link_send : NULL;
	out->recv = d ? link_recv : NULL;
	out->ctx = d;
}
