/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Intel AC'97 (the 82801 audio controller QEMU emulates as "AC97"), the output stream only.
 *
 * Two register blocks: the mixer at BAR0 (NAM) and the bus-master engine at BAR1 (NABM). Sound is
 * played by pointing a Buffer Descriptor List at PCM bytes and telling the engine to run; the
 * engine reads the list, fetches each buffer and reports progress. Everything here is from the
 * public AC'97 2.3 and Intel ICH specifications.
 *
 * What this is not: no capture, no S/PDIF, no variable-rate resampling (the codec is asked for one
 * rate and told what it got), no interrupts (the engine is polled, like the network ring, because
 * an untested vector is the one thing that can take a machine down).
 */
#ifndef DRIVERS_AC97_H
#define DRIVERS_AC97_H
#include <emberix/types.h>

/* Mixer (NAM) registers. */
#define AC97_NAM_RESET      0x00u
#define AC97_NAM_MASTER_VOL 0x02u
#define AC97_NAM_PCM_VOL    0x18u
#define AC97_NAM_EXT_AUDIO  0x2Au
#define AC97_NAM_EXT_CTRL   0x2Cu
#define AC97_NAM_PCM_RATE   0x2Cu
#define AC97_NAM_POWERDOWN  0x26u

/* Bus master (NABM) registers, relative to BAR1. */
#define AC97_PO_BDBAR 0x10u
#define AC97_PO_CIV   0x14u
#define AC97_PO_LVI   0x15u
#define AC97_PO_SR    0x16u
#define AC97_PO_PICB  0x18u
#define AC97_PO_CR    0x1Bu
#define AC97_GLOB_CNT 0x2Cu
#define AC97_GLOB_STA 0x30u

#define AC97_PO_CR_RPBM 0x01u      /* run */
#define AC97_PO_CR_RR   0x02u      /* reset registers */
#define AC97_PO_CR_LVBIE 0x04u
#define AC97_PO_CR_IOCE 0x10u
#define AC97_PO_SR_DCH  0x01u      /* DMA controller halted */
#define AC97_PO_SR_CELV 0x02u      /* current entry last valid */
#define AC97_PO_SR_LVBCI 0x04u     /* last valid buffer completed */
#define AC97_PO_SR_BCIS 0x08u      /* buffer completion interrupt status */
#define AC97_PO_SR_FIFOERR 0x10u

/* One Buffer Descriptor List entry: the physical address of a buffer, its length in samples, and
 * the flag that says the engine should stop after it. 32 entries is what the hardware allows. */
#define AC97_BDL_ENTRIES 32
#define AC97_BDL_BYTES   (AC97_BDL_ENTRIES * 8u)
#define AC97_BDL_IOC     0x80000000u

/* The two register windows, through functions so a host test can answer for a fake codec. */
struct ac97_io {
	uint8_t (*in8)(void *ctx, uint16_t port);
	void (*out8)(void *ctx, uint16_t port, uint8_t v);
	uint16_t (*in16)(void *ctx, uint16_t port);
	void (*out16)(void *ctx, uint16_t port, uint16_t v);
	uint32_t (*in32)(void *ctx, uint16_t port);
	void (*out32)(void *ctx, uint16_t port, uint32_t v);
	void *ctx;
};

struct ac97_dev {
	const struct ac97_io *io;
	uint16_t nam, nabm;          /* the two port bases */
	uint8_t *bdl;                /* AC97_BDL_BYTES, 8-byte aligned */
	const uint8_t *pcm;          /* what is being played */
	size_t pcm_len;
	unsigned rate;               /* what the codec said it would use */
	unsigned buffers_done;
	bool running;
};

/* Reset the codec (write 1 to NAM+RESET, wait for it to read back 0) and bring the engine's
 * registers to a known state. False when the codec never answers or the ports are not there. */
bool ac97_reset(struct ac97_dev *d, unsigned poll_max);
/* Ask for a sample rate; the codec answers with the rate it will actually use, 0 on failure. */
unsigned ac97_set_rate(struct ac97_dev *d, unsigned hz);
/* Master and PCM attenuation, 0 = loudest, 31 = silent, as the codec's 5-bit fields want. */
void ac97_set_volume(struct ac97_dev *d, unsigned master, unsigned pcm);
/* Point the engine at one buffer and run it. False when the device is not set up. */
bool ac97_start(struct ac97_dev *d, const uint8_t *pcm, size_t len);
/* Read the status register: returns how many buffers completed since the last call, and clears
 * the bits it read. */
unsigned ac97_poll(struct ac97_dev *d);
void ac97_stop(struct ac97_dev *d);

#endif
