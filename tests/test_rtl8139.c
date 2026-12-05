/* SPDX-License-Identifier: Apache-2.0
 * The Realtek 8139 packet path against a fake card: no PCI, no card, but every port write and
 * every ring offset goes through the same code the driver runs. The fake behaves like the card
 * where it matters: TSD is owned by the card until it finishes a frame, the receive ring is read
 * through CBR, and a packet that crosses the 8 KiB boundary continues into the slack.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "harness.h"
#include "../kernel/drivers/rtl8139.h"

#define PORT 0x00u

static uint8_t ports[0x100];
static uint16_t cbr, capr_written;
static bool have_capr;
static uint32_t tsd[RTL_TX_SLOTS], tsd_len[RTL_TX_SLOTS], tsad[RTL_TX_SLOTS];
static bool tx_completes = true;
static bool echo_rbstart = true;
static uint32_t rbst, rcr, tcr;
static uint8_t cr, imr;
static unsigned writes;

static uint32_t rd32p(uint16_t p)
{
	return (uint32_t)ports[p] | ((uint32_t)ports[p + 1] << 8) | ((uint32_t)ports[p + 2] << 16) |
	       ((uint32_t)ports[p + 3] << 24);
}

static uint8_t f_in8(void *ctx, uint16_t p)
{
	(void)ctx;
	return ports[p & 0xFF];
}
static void f_out8(void *ctx, uint16_t p, uint8_t v)
{
	(void)ctx;
	if ((p & 0xFF) == RTL_CMD)
		cr = v;
	if ((p & 0xFF) == RTL_CONFIG1)
		ports[p & 0xFF] = v;
	writes++;
}
static uint16_t f_in16(void *ctx, uint16_t p)
{
	(void)ctx;
	if (p == RTL_CBR)
		return cbr;
	if (p == RTL_CAPR)
		return capr_written;
	return (uint16_t)(ports[p & 0xFF] | ((uint16_t)ports[(p + 1) & 0xFF] << 8));
}
static void f_out16(void *ctx, uint16_t p, uint16_t v)
{
	(void)ctx;
	if (p == RTL_CAPR) {
		capr_written = v;
		have_capr = true;
	} else if (p == RTL_IMR) {
		imr = (uint8_t)v;
	}
	writes++;
}
static uint32_t f_in32(void *ctx, uint16_t p)
{
	(void)ctx;
	if (p == RTL_RBSTART)
		return echo_rbstart ? rbst : 0;
	for (unsigned i = 0; i < RTL_TX_SLOTS; i++)
		if (p == RTL_TSD0 + i * 4u)
			return tsd[i];
	return rd32p(p & 0xFF);
}
static void f_out32(void *ctx, uint16_t p, uint32_t v)
{
	(void)ctx;
	if (p == RTL_RBSTART) {
		rbst = v;
	} else if (p == RTL_RCR) {
		rcr = v;
	} else if (p == RTL_TCR) {
		tcr = v;
	} else {
		for (unsigned i = 0; i < RTL_TX_SLOTS; i++) {
			if (p == RTL_TSAD0 + i * 4u)
				tsad[i] = v;
			if (p == RTL_TSD0 + i * 4u) {
				tsd_len[i] = v & RTL_TSD_LEN;
				/* the card takes the buffer, then finishes the frame (or never does) */
				tsd[i] = tx_completes ? RTL_TSD_TOK : RTL_TSD_OWN;
			}
		}
	}
	writes++;
}

static const struct rtl8139_io fake = { f_in8, f_out8, f_in16, f_out16, f_in32, f_out32, NULL };

static uint8_t rxbuf[RTL_RX_BYTES] __attribute__((aligned(16)));
static uint8_t txbuf[RTL_TX_BYTES] __attribute__((aligned(16)));
static struct rtl8139_dev dev;

static void fresh(void)
{
	memset(ports, 0, sizeof(ports));
	memset(tsd, 0, sizeof(tsd));
	memset(tsd_len, 0, sizeof(tsd_len));
	memset(tsad, 0, sizeof(tsad));
	memset(rxbuf, 0, sizeof(rxbuf));
	memset(txbuf, 0, sizeof(txbuf));
	cbr = capr_written = 0;
	have_capr = false;
	tx_completes = true;
	echo_rbstart = true;
	rbst = rcr = tcr = 0;
	cr = imr = 0;
	writes = 0;
	CHECK(rtl8139_init(&dev, &fake, PORT, rxbuf, txbuf, 64));
}

static void put_packet(uint32_t at, uint16_t status, const uint8_t *data, uint16_t len)
{
	rxbuf[at + 0] = (uint8_t)(status & 0xFF);
	rxbuf[at + 1] = (uint8_t)(status >> 8);
	rxbuf[at + 2] = (uint8_t)(len & 0xFF);
	rxbuf[at + 3] = (uint8_t)(len >> 8);
	if (data)
		memcpy(rxbuf + at + 4, data, len);
}

static uint8_t frame[60], got[1600];

int main(void)
{
	/* ---------- init: the card is pointed at its rings and enabled ---------- */
	fresh();
	CHECK(rbst == dev.rx_phys);
	CHECK(rcr == RTL_RCR_VAL);
	CHECK(tcr == RTL_TCR_VAL);
	CHECK((cr & (RTL_CMD_RE | RTL_CMD_TE)) == (RTL_CMD_RE | RTL_CMD_TE));
	CHECK(imr == 0);                       /* the mask stays closed: receive is polled */
	CHECK(have_capr && capr_written == 0);
	CHECK(dev.capr == 0);

	/* a card that does not give its ring address back is not answering */
	fresh();
	echo_rbstart = false;
	struct rtl8139_dev dead;
	CHECK(!rtl8139_init(&dead, &fake, PORT, rxbuf, txbuf, 64));

	/* ---------- transmit: the frame goes into a slot and the card takes it ---------- */
	fresh();
	for (unsigned i = 0; i < sizeof(frame); i++)
		frame[i] = (uint8_t)(0xA0 + i);
	CHECK(rtl8139_send(&dev, frame, sizeof(frame)));
	CHECK(dev.tx_sent == 1);
	CHECK(tsad[0] == dev.tx_phys[0]);
	CHECK(tsd_len[0] == sizeof(frame));
	CHECK(memcmp(txbuf, frame, sizeof(frame)) == 0);   /* the bytes really are in the slot */

	/* the next frame goes into the next slot, not over the last one */
	CHECK(rtl8139_send(&dev, frame, sizeof(frame)));
	CHECK(dev.tx_sent == 2);
	CHECK(tsad[1] == dev.tx_phys[1]);

	/* a card that never finishes costs the bounded wait and says so */
	fresh();
	tx_completes = false;
	CHECK(!rtl8139_send(&dev, frame, sizeof(frame)));
	CHECK(dev.tx_stall == 1);
	CHECK(dev.tx_sent == 0);

	/* a frame shorter than an Ethernet header is refused without touching the card */
	fresh();
	CHECK(!rtl8139_send(&dev, frame, 10));
	CHECK(dev.tx_stall == 0);
	CHECK(dev.tx_sent == 0);

	/* ---------- receive: CBR says what has arrived, CAPR says what has been read ---------- */
	fresh();
	put_packet(0, RTL_RX_ROK, frame, sizeof(frame));
	cbr = 64;                              /* 4 byte header plus 60 bytes, rounded to 4 */
	CHECK(rtl8139_recv(&dev, got, sizeof(got)) == sizeof(frame));
	CHECK(memcmp(got, frame, sizeof(frame)) == 0);
	CHECK(dev.rx_frames == 1);
	CHECK(dev.capr == 64);
	CHECK(capr_written == (uint16_t)((64u - 16u) & 0xFFFCu));   /* published 16 bytes behind */

	/* a second packet right behind the first one */
	put_packet(64, RTL_RX_ROK, frame + 10, 40);
	cbr = 108;
	CHECK(rtl8139_recv(&dev, got, sizeof(got)) == 40);
	CHECK(memcmp(got, frame + 10, 40) == 0);
	CHECK(dev.rx_frames == 2);

	/* nothing new: the card has not moved */
	CHECK(rtl8139_recv(&dev, got, sizeof(got)) == 0);

	/* a packet the card marked bad is counted and skipped, and the read pointer still moves */
	put_packet(108, 0, frame, 60);
	cbr = 172;
	CHECK(rtl8139_recv(&dev, got, sizeof(got)) == 0);
	CHECK(dev.rx_dropped == 1);
	CHECK(dev.capr == 172);

	/* a caller buffer that is too small drops the packet rather than truncating it */
	put_packet(172, RTL_RX_ROK, frame, 60);
	cbr = 236;
	CHECK(rtl8139_recv(&dev, got, 32) == 0);
	CHECK(dev.rx_dropped == 2);
	CHECK(dev.capr == 236);

	/* ---------- a packet that crosses the 8 KiB boundary ---------- */
	fresh();
	dev.capr = 8180;
	for (unsigned i = 0; i < sizeof(frame); i++)
		frame[i] = (uint8_t)(i * 7 + 3);
	put_packet(8180, RTL_RX_ROK, frame, sizeof(frame));   /* its tail lands in the slack */
	cbr = (uint16_t)((8180u + 64u) & (RTL_RX_RING - 1u));
	CHECK(rtl8139_recv(&dev, got, sizeof(got)) == sizeof(frame));
	CHECK(memcmp(got, frame, sizeof(frame)) == 0);
	CHECK(dev.capr == 52);                 /* the read pointer wrapped to the start */

	/* ---------- the netstack seam carries a frame both ways ---------- */
	fresh();
	struct net_link link;
	rtl8139_link(&dev, &link);
	CHECK(link.send != NULL && link.recv != NULL && link.ctx == &dev);
	CHECK(link.send(link.ctx, frame, sizeof(frame)));
	put_packet(0, RTL_RX_ROK, frame, sizeof(frame));
	cbr = 64;
	CHECK(link.recv(link.ctx, got, sizeof(got)) == sizeof(frame));
	CHECK(memcmp(got, frame, sizeof(frame)) == 0);

	printf("rtl8139: %u sent, %u stalled, %u frames, %u dropped\n", dev.tx_sent, dev.tx_stall,
	       dev.rx_frames, dev.rx_dropped);
	TEST_DONE();
}
