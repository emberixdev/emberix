/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The descriptor ring of an Intel 8254x (e1000) card, as arithmetic that a host test can drive.
 *
 * What this is: the ring half of the driver, taken from the public 8254x datasheet - the register
 * map, the legacy transmit and receive descriptors, and the rules that decide when a slot belongs
 * to the card and when it belongs to the driver. The MMIO accesses come in through `struct
 * e1000_io` so the same code runs against a real BAR and against a fake window in a test.
 *
 * What this is not: nothing here touches PCI, interrupts or the netstack. `e1000_link` wraps a
 * ring pair into the two-function `struct net_link` that netstack.h asks for, and that is the seam
 * where the driver meets the protocol code.
 */
#ifndef DRIVERS_E1000_H
#define DRIVERS_E1000_H
#include <emberix/types.h>
#include "netstack.h"

/* Registers, offsets into BAR0. */
#define E1000_CTRL   0x0000u
#define E1000_STATUS 0x0008u
#define E1000_ICR    0x00C0u
#define E1000_IMS    0x00D0u
#define E1000_IMC    0x00D8u
#define E1000_RCTL   0x0100u
#define E1000_TCTL   0x0400u
#define E1000_TIPG   0x0410u
#define E1000_TDBAL  0x3800u
#define E1000_TDBAH  0x3804u
#define E1000_TDLEN  0x3808u
#define E1000_TDH    0x3810u
#define E1000_TDT    0x3818u
#define E1000_RDBAL  0x2800u
#define E1000_RDBAH  0x2804u
#define E1000_RDLEN  0x2808u
#define E1000_RDH    0x2810u
#define E1000_RDT    0x2818u
#define E1000_RAL0   0x5400u
#define E1000_RAH0   0x5404u

#define E1000_CTRL_RST    (1u << 26)
#define E1000_CTRL_SLU    (1u << 6)
#define E1000_RCTL_EN     (1u << 1)
#define E1000_RCTL_BAM    (1u << 15)
#define E1000_RCTL_SECRC  (1u << 26)
#define E1000_RCTL_SZ_2048 (0u << 16)
#define E1000_TCTL_EN     (1u << 1)
#define E1000_TCTL_PSP    (1u << 3)
#define E1000_TCTL_CT     (0x10u << 4)
#define E1000_TCTL_COLD   (0x40u << 12)

/* One descriptor, legacy format: 16 bytes, and the status byte is the ownership flag. */
#define E1000_TXD_CMD_EOP 0x01u
#define E1000_TXD_CMD_IFCS 0x02u
#define E1000_TXD_CMD_RS  0x08u
#define E1000_TXD_STAT_DD 0x01u
#define E1000_RXD_STAT_DD 0x01u
#define E1000_RXD_STAT_EOP 0x02u

struct e1000_desc {
	uint64_t addr;
	uint16_t len;
	uint8_t cso;
	uint8_t cmd;
	uint8_t status;
	uint8_t css;
	uint16_t special;
} __attribute__((packed));

/* How the ring reaches the card: four 32-bit accesses, so a test can count them. */
struct e1000_io {
	uint32_t (*in32)(void *ctx, uint32_t off);
	void (*out32)(void *ctx, uint32_t off, uint32_t value);
	void *ctx;
};

#define E1000_RING_SLOTS 32
#define E1000_FRAME_MAX  2048

struct e1000_ring {
	const struct e1000_io *io;
	struct e1000_desc *tx, *rx;          /* the descriptors the card reads */
	uint8_t *tx_buf, *rx_buf;            /* E1000_RING_SLOTS * E1000_FRAME_MAX each */
	uint32_t tx_head, tx_tail;           /* driver's view: next to reclaim, next to fill */
	uint32_t tx_free;                    /* slots the card does not own */
	uint32_t rx_head;                    /* next to read; the card owns the rest */
	uint32_t tx_done, rx_frames, tx_stall;
};

/* How much memory a ring needs: the two descriptor arrays and the two frame arrays, laid out from
 * one block the kernel owns (the card reads and writes it by physical address, so it must be
 * contiguous and it must not move). */
#define E1000_RING_BYTES (2u * E1000_RING_SLOTS * sizeof(struct e1000_desc) + \
			  2u * E1000_RING_SLOTS * E1000_FRAME_MAX)

/* Carve a ring out of one block: descriptors first, 16-byte aligned, then the frame buffers.
 * False when the block is too small. */
bool e1000_ring_from(struct e1000_ring *r, const struct e1000_io *io, uint8_t *block,
		     size_t len);

/* Point a ring at its memory and hand every receive slot to the card. False if anything is null. */
bool e1000_ring_init(struct e1000_ring *r, const struct e1000_io *io, struct e1000_desc *tx,
		     struct e1000_desc *rx, uint8_t *tx_buf, uint8_t *rx_buf);
/* Send one frame. False when the ring is full or the frame is too long for a slot. */
bool e1000_send(struct e1000_ring *r, const uint8_t *frame, size_t len);
/* Take the next received frame. 0 when the card has not finished one. */
size_t e1000_recv(struct e1000_ring *r, uint8_t *out, size_t cap);
/* Reclaim transmit slots the card has finished with. Returns how many. */
unsigned e1000_reap(struct e1000_ring *r);

/* The bring-up sequence, as a pure function over the register window: reset, wait for the reset
 * bit to clear, read the MAC out of RAL0/RAH0, program the transmit and receive control, the
 * inter-packet gap and the interrupt mask. False when the card never came out of reset or when the
 * MAC it reports is all ones (a card that is not answering). `poll_max` bounds every wait. */
#define E1000_CTRL_RST_BIT  (1u << 26)
#define E1000_STATUS_LU     (1u << 1)
#define E1000_TCTL_VAL      (E1000_TCTL_EN | E1000_TCTL_PSP | E1000_TCTL_CT | E1000_TCTL_COLD)
#define E1000_RCTL_VAL      (E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SECRC | E1000_RCTL_SZ_2048)
#define E1000_TIPG_VAL      0x0060200Au
#define E1000_IMS_VAL       (E1000_ICR_RXT0 | E1000_ICR_TXDW)

bool e1000_reset(const struct e1000_io *io, unsigned poll_max);
bool e1000_mac_read(const struct e1000_io *io, uint8_t mac[6]);
bool e1000_hw_init(const struct e1000_io *io, uint8_t mac[6], unsigned poll_max);

/* The interrupt line: read ICR, hand every finished frame to `deliver`, and answer the card.
 * Returns the number of frames delivered, 0 when the interrupt was not a receive one. */
#define E1000_ICR_RXT0 0x00000080u
#define E1000_ICR_TXDW 0x00000001u
unsigned e1000_irq(struct e1000_ring *r, size_t (*deliver)(void *ctx, const uint8_t *frame,
							   size_t len), void *ctx);

/* The interrupt mask, as the card sees it: IMS programs which events assert the line, IMC masks
 * them all. Both are write-only on the card, so a host test reads back what was written. */
void e1000_intr_mask(struct e1000_ring *r, bool on);
/* Read the cause register and clear it - the card deasserts its line when this is done - and
 * return the bits, so the caller can say what woke it. */
uint32_t e1000_intr_ack(struct e1000_ring *r);

/* The netstack seam: a ring pair as the two functions netstack.h asks for. */
void e1000_link(struct e1000_ring *r, struct net_link *out);

#endif
