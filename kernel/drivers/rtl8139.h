/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The packet path of a Realtek 8139, as arithmetic a host test can drive.
 *
 * What this is: the 8 KiB receive ring and the four transmit buffers, taken from the public
 * 8139C datasheet, programmed through the card's I/O ports only (PIO), which is what a VM gives
 * it. Every wait is bounded, and the port accesses come in through `struct rtl8139_io`, so the
 * same code runs against a real BAR and against a fake card in a test.
 *
 * What this is not: no interrupts (the card's mask stays closed and receive is polled, exactly as
 * the e1000 path is), no PCI, no protocol stack. `rtl8139_link` wraps the pair into the
 * two-function `struct net_link` that netstack.h asks for, which is the seam the shell's `ping`
 * uses, so the same ping works whichever card the machine has.
 */
#ifndef DRIVERS_RTL8139_H
#define DRIVERS_RTL8139_H
#include <emberix/types.h>
#include "netstack.h"

/* Registers, offsets from the I/O BAR. */
#define RTL_IDR0    0x00u
#define RTL_TSD0    0x10u
#define RTL_TSAD0   0x20u
#define RTL_RBSTART 0x30u
#define RTL_CMD     0x37u
#define RTL_CAPR    0x38u
#define RTL_CBR     0x3Au
#define RTL_IMR     0x3Cu
#define RTL_ISR     0x3Eu
#define RTL_TCR     0x40u
#define RTL_RCR     0x44u
#define RTL_CONFIG1 0x52u

/* CR bits: reset, receiver enable, transmitter enable. */
#define RTL_CMD_RESET 0x10u
#define RTL_CMD_RE    0x08u
#define RTL_CMD_TE    0x04u

/* TSD bits: the length is the low 13 bits; OWN is set while the card holds the buffer, TOK when
 * the frame went out, TUN when it did not. */
#define RTL_TSD_OWN 0x00002000u
#define RTL_TSD_TOK 0x00008000u
#define RTL_TSD_TUN 0x00004000u
#define RTL_TSD_LEN 0x00001FFFu

/* The receive header's status word: ROK says the frame arrived whole. */
#define RTL_RX_ROK 0x0001u
#define RTL_RX_FAE 0x0002u
#define RTL_RX_CRC 0x0004u

/* RCR: accept physical match, multicast and broadcast, and hand the card an unlimited DMA burst.
 * TCR: the same burst for transmit. Both are the datasheet's values for a polled driver. */
#define RTL_RCR_VAL 0x0000070Eu
#define RTL_TCR_VAL 0x00000700u

#define RTL_RX_RING  8192u
#define RTL_FRAME_MAX 1536u
/* The ring plus the 16-byte gap the card keeps plus one frame of slack: a packet that crosses the
 * 8 KiB boundary continues into the slack, so one contiguous read gets the whole frame. */
#define RTL_RX_BYTES (RTL_RX_RING + 16u + RTL_FRAME_MAX)
#define RTL_TX_SLOTS 4
#define RTL_TX_SLOT  2048u
#define RTL_TX_BYTES (RTL_TX_SLOTS * RTL_TX_SLOT)

struct rtl8139_io {
	uint8_t (*in8)(void *ctx, uint16_t port);
	void (*out8)(void *ctx, uint16_t port, uint8_t value);
	uint16_t (*in16)(void *ctx, uint16_t port);
	void (*out16)(void *ctx, uint16_t port, uint16_t value);
	uint32_t (*in32)(void *ctx, uint16_t port);
	void (*out32)(void *ctx, uint16_t port, uint32_t value);
	void *ctx;
};

struct rtl8139_dev {
	const struct rtl8139_io *io;
	uint16_t port;
	uint8_t *rx;                    /* RTL_RX_BYTES, 16-byte aligned, the card reads it */
	uint8_t *tx;                    /* RTL_TX_BYTES, 16-byte aligned */
	uint32_t rx_phys;
	uint32_t tx_phys[RTL_TX_SLOTS];
	uint32_t capr;                  /* the next packet to read, inside the ring */
	uint32_t tx_next;               /* the slot to try next */
	unsigned poll_max;              /* how many reads a wait costs before it gives up */
	unsigned tx_sent, tx_stall;
	unsigned rx_frames, rx_dropped;
};

/* Point the card at its two buffers and enable the receiver and the transmitter. The mask stays
 * closed: receive is polled. False when the card does not read back the ring address it was
 * given, which is what a card that is not answering looks like. */
bool rtl8139_init(struct rtl8139_dev *d, const struct rtl8139_io *io, uint16_t port, uint8_t *rx,
		  uint8_t *tx, unsigned poll_max);

/* Send one whole Ethernet frame. False when every slot is still the card's or when the card never
 * finished the frame inside poll_max reads. */
bool rtl8139_send(struct rtl8139_dev *d, const uint8_t *frame, size_t len);

/* Take the next received frame. 0 when the card has written nothing since the last read, or when
 * the packet in front of the read pointer was bad - which is counted and skipped. */
size_t rtl8139_recv(struct rtl8139_dev *d, uint8_t *out, size_t cap);

/* The netstack seam: this card as the two functions netstack.h asks for. */
void rtl8139_link(struct rtl8139_dev *d, struct net_link *out);

#endif
