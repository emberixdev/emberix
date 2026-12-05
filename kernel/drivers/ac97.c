/* SPDX-License-Identifier: Apache-2.0 */
#include "ac97.h"

static uint16_t nam_in16(struct ac97_dev *d, uint16_t off)
{
	return d->io->in16(d->io->ctx, (uint16_t)(d->nam + off));
}
static void nam_out16(struct ac97_dev *d, uint16_t off, uint16_t v)
{
	d->io->out16(d->io->ctx, (uint16_t)(d->nam + off), v);
}
static uint8_t bm_in8(struct ac97_dev *d, uint16_t off)
{
	return d->io->in8(d->io->ctx, (uint16_t)(d->nabm + off));
}
static void bm_out8(struct ac97_dev *d, uint16_t off, uint8_t v)
{
	d->io->out8(d->io->ctx, (uint16_t)(d->nabm + off), v);
}
static void bm_out32(struct ac97_dev *d, uint16_t off, uint32_t v)
{
	d->io->out32(d->io->ctx, (uint16_t)(d->nabm + off), v);
}

bool ac97_reset(struct ac97_dev *d, unsigned poll_max)
{
	if (!d || !d->io || !d->io->in16 || !d->io->out16 || !d->io->in8 || !d->io->out8 ||
	    !d->io->out32 || !d->nam || !d->nabm || poll_max == 0)
		return false;
	d->running = false;
	d->buffers_done = 0;
	/* stop the engine before touching the list, then reset its registers */
	bm_out8(d, AC97_PO_CR, 0);
	bm_out8(d, AC97_PO_CR, AC97_PO_CR_RR);
	/* the reset bit in the mixer clears itself when the codec is ready */
	nam_out16(d, AC97_NAM_RESET, 1);
	for (unsigned i = 0; i < poll_max; i++)
		if (nam_in16(d, AC97_NAM_RESET) == 0)
			goto ready;
	return false;
ready:
	/* power everything up, then leave the volumes to the caller */
	nam_out16(d, AC97_NAM_POWERDOWN, 0);
	return true;
}

unsigned ac97_set_rate(struct ac97_dev *d, unsigned hz)
{
	if (!d || !d->io || !d->io->in16 || !d->io->out16 || !d->nam)
		return 0;
	if (hz < 4000)
		hz = 4000;
	if (hz > 48000)
		hz = 48000;
	/* the register is two 16-bit fields, front DAC rate in both halves */
	nam_out16(d, AC97_NAM_PCM_RATE, (uint16_t)((hz << 16) >> 16));
	nam_out16(d, AC97_NAM_PCM_RATE, (uint16_t)hz);
	uint16_t back = nam_in16(d, AC97_NAM_PCM_RATE);
	d->rate = back ? back : hz;
	return d->rate;
}

void ac97_set_volume(struct ac97_dev *d, unsigned master, unsigned pcm)
{
	if (!d || !d->io || !d->io->out16 || !d->nam)
		return;
	if (master > 31)
		master = 31;
	if (pcm > 31)
		pcm = 31;
	/* two 5-bit attenuation fields, left in the high byte and right in the low, mute bit clear */
	uint16_t m = (uint16_t)((master << 8) | master);
	uint16_t p = (uint16_t)((pcm << 8) | pcm);
	nam_out16(d, AC97_NAM_MASTER_VOL, m);
	nam_out16(d, AC97_NAM_PCM_VOL, p);
}

bool ac97_start(struct ac97_dev *d, const uint8_t *pcm, size_t len)
{
	if (!d || !pcm || len == 0 || !d->bdl || !d->io || !d->io->out8 || !d->io->out32)
		return false;
	d->pcm = pcm;
	d->pcm_len = len;
	d->buffers_done = 0;
	/* one buffer, one entry, and the flag that says it is the last one */
	uint32_t addr = (uint32_t)(uintptr_t)pcm;
	uint32_t len_samples = (uint32_t)(len / 2);       /* 16-bit samples */
	uint8_t *e = d->bdl;
	for (unsigned i = 0; i < 4; i++)
		e[i] = (uint8_t)(addr >> (8 * i));
	for (unsigned i = 0; i < 2; i++)
		e[4 + i] = (uint8_t)(len_samples >> (8 * i));
	e[6] = 0;
	e[7] = 0x80;                                       /* IOC */
	bm_out8(d, AC97_PO_CR, 0);                         /* stop before re-pointing */
	bm_out32(d, AC97_PO_BDBAR, (uint32_t)(uintptr_t)d->bdl);
	bm_out8(d, AC97_PO_LVI, 0);                        /* the only entry is the last valid one */
	bm_out8(d, AC97_PO_SR, AC97_PO_SR_DCH | AC97_PO_SR_LVBCI | AC97_PO_SR_BCIS);
	bm_out8(d, AC97_PO_CR, AC97_PO_CR_RPBM);           /* run */
	d->running = true;
	return true;
}

unsigned ac97_poll(struct ac97_dev *d)
{
	if (!d || !d->io || !d->io->in8 || !d->io->out8 || !d->nabm)
		return 0;
	uint8_t sr = bm_in8(d, AC97_PO_SR);
	if (!sr)
		return 0;
	unsigned n = 0;
	if (sr & AC97_PO_SR_LVBCI)
		n = 1;
	/* write the bits back to clear them, which is how the engine acknowledges */
	bm_out8(d, AC97_PO_SR, (uint8_t)(sr & (AC97_PO_SR_LVBCI | AC97_PO_SR_BCIS | AC97_PO_SR_DCH)));
	d->buffers_done += n;
	if (sr & AC97_PO_SR_DCH)
		d->running = false;
	return n;
}

void ac97_stop(struct ac97_dev *d)
{
	if (!d || !d->io || !d->io->out8 || !d->nabm)
		return;
	bm_out8(d, AC97_PO_CR, 0);
	d->running = false;
}
