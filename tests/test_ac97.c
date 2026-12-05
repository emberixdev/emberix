/* SPDX-License-Identifier: Apache-2.0
 * The AC'97 output stream, driven against a fake codec: the reset handshake, the rate and volume
 * registers, the buffer descriptor list, and the run/status bits.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "harness.h"
#include "../kernel/drivers/ac97.h"

static uint8_t nam[256], nabm[256];
static unsigned writes;
static bool codec_stuck;
static uint16_t last_nam_off;
static uint16_t last_nam_val;

static uint8_t f_in8(void *c, uint16_t p) { (void)c; return nabm[p & 0xFF]; }
static void f_out8(void *c, uint16_t p, uint8_t v)
{
	(void)c;
	if ((p & 0xFF) == AC97_PO_SR)
		nabm[p & 0xFF] &= (uint8_t)~v;   /* write one to clear, the way the engine behaves */
	else
		nabm[p & 0xFF] = v;
	writes++;
}
static uint16_t f_in16(void *c, uint16_t p) { (void)c; return (uint16_t)(nam[(p & 0xFF)] | (nam[(p & 0xFF) + 1] << 8)); }
static void f_out16(void *c, uint16_t p, uint16_t v)
{
	(void)c;
	/* a real codec clears its reset bit by itself; a stuck one does not */
	if ((p & 0xFF) == AC97_NAM_RESET)
		nam[p & 0xFF] = codec_stuck ? 1 : 0;
	else {
		nam[(p & 0xFF)] = (uint8_t)v;
		nam[(p & 0xFF) + 1] = (uint8_t)(v >> 8);
	}
	last_nam_off = (uint16_t)(p & 0xFF);
	last_nam_val = v;
	writes++;
}
static uint32_t f_in32(void *c, uint16_t p) { (void)c; (void)p; return 0; }
static void f_out32(void *c, uint16_t p, uint32_t v)
{
	(void)c;
	nabm[(p & 0xFF)] = (uint8_t)v;
	nabm[(p & 0xFF) + 1] = (uint8_t)(v >> 8);
	nabm[(p & 0xFF) + 2] = (uint8_t)(v >> 16);
	nabm[(p & 0xFF) + 3] = (uint8_t)(v >> 24);
	writes++;
}

static const struct ac97_io fake = { f_in8, f_out8, f_in16, f_out16, f_in32, f_out32, NULL };

static uint8_t bdl[AC97_BDL_BYTES] __attribute__((aligned(8)));
static int16_t pcm[800];
static struct ac97_dev dev;

static void reset(void)
{
	memset(nam, 0, sizeof(nam));
	memset(nabm, 0, sizeof(nabm));
	memset(bdl, 0, sizeof(bdl));
	writes = 0;
	codec_stuck = false;
	last_nam_off = last_nam_val = 0;
	memset(&dev, 0, sizeof(dev));
	dev.io = &fake;
	dev.nam = 0x1000;
	dev.nabm = 0x1100;
	dev.bdl = bdl;
}

int main(void)
{
	CHECK(!ac97_reset(NULL, 10));
	reset();
	dev.io = NULL;
	CHECK(!ac97_reset(&dev, 10));
	reset();
	dev.nam = 0;
	CHECK(!ac97_reset(&dev, 10));

	/* a codec that never clears its reset bit is refused, and the engine was stopped first */
	reset();
	codec_stuck = true;
	CHECK(!ac97_reset(&dev, 5));
	CHECK(nabm[AC97_PO_CR] == AC97_PO_CR_RR);      /* stop, then reset the registers */
	/* a normal codec: reset, engine reset, power up */
	reset();
	CHECK(ac97_reset(&dev, 5));
	CHECK(nam[AC97_NAM_POWERDOWN] == 0 && nam[AC97_NAM_POWERDOWN + 1] == 0);

	/* the rate register takes the rate in its low half and reports it back */
	reset();
	CHECK(ac97_set_rate(&dev, 8000) == 8000);
	CHECK(last_nam_off == AC97_NAM_PCM_RATE && last_nam_val == 8000);
	CHECK(ac97_set_rate(&dev, 100000) == 48000);   /* clamped, and said so */
	CHECK(ac97_set_rate(&dev, 1) == 4000);

	/* volumes: two 5-bit attenuation fields, 0 loudest, 31 silent */
	reset();
	ac97_set_volume(&dev, 0, 0);
	CHECK(nam[AC97_NAM_MASTER_VOL] == 0x00 && nam[AC97_NAM_MASTER_VOL + 1] == 0x00);
	ac97_set_volume(&dev, 8, 4);
	CHECK(nam[AC97_NAM_MASTER_VOL] == 0x08 && nam[AC97_NAM_MASTER_VOL + 1] == 0x08);
	CHECK(nam[AC97_NAM_PCM_VOL] == 0x04 && nam[AC97_NAM_PCM_VOL + 1] == 0x04);
	ac97_set_volume(&dev, 99, 99);                 /* clamped */
	CHECK(nam[AC97_NAM_MASTER_VOL] == 31);

	/* the descriptor list: address, length in samples, and the interrupt-on-complete flag */
	reset();
	CHECK(!ac97_start(&dev, NULL, 0));
	CHECK(!ac97_start(&dev, (const uint8_t *)pcm, 0));
	CHECK(ac97_start(&dev, (const uint8_t *)pcm, sizeof(pcm)));
	uint32_t addr = (uint32_t)(uintptr_t)pcm;
	CHECK(bdl[0] == (uint8_t)addr && bdl[3] == (uint8_t)(addr >> 24));
	/* 800 samples of 16 bits: 0x320, little-endian in the two length bytes */
	CHECK(bdl[4] == 0x20 && bdl[5] == 0x03);
	CHECK(bdl[7] == 0x80);                                        /* IOC */
	uint32_t bdbar = (uint32_t)nabm[AC97_PO_BDBAR] |
			 ((uint32_t)nabm[AC97_PO_BDBAR + 1] << 8) |
			 ((uint32_t)nabm[AC97_PO_BDBAR + 2] << 16) |
			 ((uint32_t)nabm[AC97_PO_BDBAR + 3] << 24);
	CHECK(bdbar == (uint32_t)(uintptr_t)bdl);
	CHECK(nabm[AC97_PO_LVI] == 0);
	CHECK(nabm[AC97_PO_CR] == AC97_PO_CR_RPBM);
	CHECK(dev.running);

	/* status: nothing set means nothing done; a completion is counted once and cleared */
	CHECK(ac97_poll(&dev) == 0);
	nabm[AC97_PO_SR] = AC97_PO_SR_LVBCI;
	CHECK(ac97_poll(&dev) == 1);
	CHECK(nabm[AC97_PO_SR] == 0);
	CHECK(dev.buffers_done == 1);
	CHECK(ac97_poll(&dev) == 0);
	/* the halted bit ends the stream */
	nabm[AC97_PO_SR] = AC97_PO_SR_DCH;
	CHECK(ac97_poll(&dev) == 0);
	CHECK(!dev.running);

	/* stop leaves the engine off and says so */
	reset();
	CHECK(ac97_start(&dev, (const uint8_t *)pcm, sizeof(pcm)));
	ac97_stop(&dev);
	CHECK(nabm[AC97_PO_CR] == 0 && !dev.running);

	TEST_DONE();
}
