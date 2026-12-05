/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "audio.h"

/* AC'97: the mixer registers live in the NAM BAR, the bus-master registers in the NABM BAR. */
#define AC97_NAM_VENDOR1 0x7Cu
#define AC97_NAM_VENDOR2 0x7Eu
#define AC97_NABM_GLOB_CNT 0x2Cu

/* Intel HDA controller registers. */
#define HDA_GCTL     0x08u
#define HDA_STATESTS 0x0Eu
#define HDA_GCTL_CRST 0x1u

#define AUDIO_POLL_MAX 100000u

static uint16_t hw_in16(void *ctx, uint16_t port)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	return 0xFFFFu;
#else
	return inw(port);
#endif
}

static void hw_out16(void *ctx, uint16_t port, uint16_t value)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	(void)value;
#else
	outw(port, value);
#endif
}

static uint32_t hw_in32(void *ctx, uint16_t port)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	return 0xFFFFFFFFu;
#else
	return inl(port);
#endif
}

static void hw_out32(void *ctx, uint16_t port, uint32_t value)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	(void)value;
#else
	outl(port, value);
#endif
}

static uint8_t hw_in8(void *ctx, uint16_t port)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	return 0xFFu;
#else
	return inb(port);
#endif
}

static void hw_out8(void *ctx, uint16_t port, uint8_t value)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	(void)value;
#else
	outb(port, value);
#endif
}

static const struct audio_io hardware = { hw_in16, hw_out16, hw_in32, hw_out32, NULL, hw_in8,
					  hw_out8 };

const struct audio_io *audio_hardware_io(void)
{
	return &hardware;
}

/* ---- the output stream ---------------------------------------------------------------------
 * The AC'97 engine in ac97.c, driven over the port pair the probe found. The descriptor list is
 * static: the engine reads it by physical address, so it must not move. */
#include "ac97.h"

static uint8_t ac97_bdl[AC97_BDL_BYTES] __attribute__((aligned(8)));
static struct ac97_dev ac97;
static bool ac97_up;
static char ac97_why[64] = "no audio device was started";   /* what the start decided */
static char ac97_last[64];                                  /* what the last play decided */
static bool ac97_last_play;
static struct ac97_io stream_io;

static uint8_t a_in8(void *ctx, uint16_t port)
{
	const struct audio_io *io = ctx;
	return io->in8(io->ctx, port);
}
static void a_out8(void *ctx, uint16_t port, uint8_t v)
{
	const struct audio_io *io = ctx;
	io->out8(io->ctx, port, v);
}
static uint16_t a_in16(void *ctx, uint16_t port)
{
	const struct audio_io *io = ctx;
	return io->in16(io->ctx, port);
}
static void a_out16(void *ctx, uint16_t port, uint16_t v)
{
	const struct audio_io *io = ctx;
	io->out16(io->ctx, port, v);
}
static uint32_t a_in32(void *ctx, uint16_t port)
{
	const struct audio_io *io = ctx;
	return io->in32(io->ctx, port);
}
static void a_out32(void *ctx, uint16_t port, uint32_t v)
{
	const struct audio_io *io = ctx;
	io->out32(io->ctx, port, v);
}

bool audio_start(struct audio_device *a)
{
	ac97_up = false;
	ac97_last_play = false;
	if (!a || a->kind != AUDIO_AC97 || !a->nam || !a->nabm) {
		ksnprintf(ac97_why, sizeof(ac97_why), "no AC'97 codec to start");
		return false;
	}
	const struct audio_io *io = audio_hardware_io();
	if (!io || !io->in8 || !io->out8) {
		ksnprintf(ac97_why, sizeof(ac97_why), "no byte access to the codec's ports");
		return false;
	}
	stream_io.in8 = a_in8;
	stream_io.out8 = a_out8;
	stream_io.in16 = a_in16;
	stream_io.out16 = a_out16;
	stream_io.in32 = a_in32;
	stream_io.out32 = a_out32;
	stream_io.ctx = (void *)io;
	memset(&ac97, 0, sizeof(ac97));
	ac97.io = &stream_io;
	ac97.nam = a->nam;
	ac97.nabm = a->nabm;
	ac97.bdl = ac97_bdl;
	if (!ac97_reset(&ac97, 200000u)) {
		ksnprintf(ac97_why, sizeof(ac97_why), "the codec did not answer its reset");
		return false;
	}
	unsigned rate = ac97_set_rate(&ac97, 44100);
	if (!rate) {
		ksnprintf(ac97_why, sizeof(ac97_why), "the codec refused a sample rate");
		return false;
	}
	ac97_set_volume(&ac97, 0, 0);
	ac97_up = true;
	ksnprintf(ac97_why, sizeof(ac97_why), "ac97 ready at %u Hz", rate);
	return true;
}

bool audio_ready(void)
{
	return ac97_up;
}

bool audio_play(const int16_t *pcm, size_t samples)
{
	ac97_last_play = true;
	if (!ac97_up) {
		ksnprintf(ac97_last, sizeof(ac97_last), "no audio stream: %s", ac97_why);
		return false;
	}
	if (!pcm || samples == 0 || samples * 2 > 0x10000u) {
		ksnprintf(ac97_last, sizeof(ac97_last), "the buffer is empty or too long for one entry");
		return false;
	}
	if (!ac97_start(&ac97, (const uint8_t *)pcm, samples * 2)) {
		ksnprintf(ac97_last, sizeof(ac97_last), "the engine would not start");
		return false;
	}
	/* the engine is polled: every wait in this kernel is bounded */
	for (unsigned i = 0; i < 2000000u && ac97.running; i++)
		(void)ac97_poll(&ac97);
	if (ac97.running) {
		ac97_stop(&ac97);
		ksnprintf(ac97_last, sizeof(ac97_last), "the engine never finished the buffer");
		return false;
	}
	ksnprintf(ac97_last, sizeof(ac97_last), "played %u samples", (unsigned)samples);
	return true;
}

const char *audio_note(void)
{
	return ac97_last_play ? ac97_last : ac97_why;
}

bool audio_probe(struct audio_device *a, const struct pci_device *d, const struct audio_io *io)
{
	if (!a || !d)
		return false;
	memset(a, 0, sizeof(*a));
	a->kind = AUDIO_NONE;

	if (d->vendor == 0x8086u && d->device == 0x2415u) {
		a->kind = AUDIO_AC97;
		ksnprintf(a->name, sizeof(a->name), "ac97");
		if (!pci_bar_is_io(d, 0) || !pci_bar_is_io(d, 1)) {
			ksnprintf(a->note, sizeof(a->note), "no I/O BARs; not initialised");
			return false;
		}
		if (!io || !io->in16 || !io->out16 || !io->in32 || !io->out32) {
			ksnprintf(a->note, sizeof(a->note), "no port access; not initialised");
			return false;
		}
		uint16_t nam = (uint16_t)(d->bar[0] & ~3u);
		uint16_t nabm = (uint16_t)(d->bar[1] & ~3u);
		a->nam = nam;
		a->nabm = nabm;
		io->out32(io->ctx, (uint16_t)(nabm + AC97_NABM_GLOB_CNT), 0x2u);   /* cold reset */
		for (unsigned i = 0; i < 1000; i++)
			(void)io->in32(io->ctx, (uint16_t)(nabm + AC97_NABM_GLOB_CNT));
		io->out32(io->ctx, (uint16_t)(nabm + AC97_NABM_GLOB_CNT), 0x0u);
		a->vendor_id = io->in16(io->ctx, (uint16_t)(nam + AC97_NAM_VENDOR1));
		a->device_id = io->in16(io->ctx, (uint16_t)(nam + AC97_NAM_VENDOR2));
		a->codecs = (a->vendor_id == 0xFFFFu && a->device_id == 0xFFFFu) ? 0 : 1;
		a->init_ok = a->codecs > 0;
		ksnprintf(a->note, sizeof(a->note), a->init_ok ? "codec answered, no PCM path yet"
							       : "no codec answered");
		return a->init_ok;
	}

	if (d->vendor == 0x8086u && (d->device == 0x2668u || d->device == 0x293Eu)) {
		a->kind = AUDIO_HDA;
		ksnprintf(a->name, sizeof(a->name), "hda");
		uint32_t base = pci_bar_mmio(d, 0);
		if (!base) {
			ksnprintf(a->note, sizeof(a->note), "no memory BAR; not initialised");
			return false;
		}
		volatile uint32_t *gctl = (volatile uint32_t *)(uintptr_t)(base + HDA_GCTL);
		uint32_t v = *gctl;
		*gctl = v & ~HDA_GCTL_CRST;
		unsigned spins = 0;
		while ((*gctl & HDA_GCTL_CRST) && spins < AUDIO_POLL_MAX)
			spins++;
		*gctl = *gctl | HDA_GCTL_CRST;
		spins = 0;
		while (!(*gctl & HDA_GCTL_CRST) && spins < AUDIO_POLL_MAX)
			spins++;
		if (spins >= AUDIO_POLL_MAX) {
			ksnprintf(a->note, sizeof(a->note), "controller did not come out of reset");
			return false;
		}
		uint16_t states = (uint16_t)(*(volatile uint16_t *)(uintptr_t)(base + HDA_STATESTS));
		unsigned n = 0;
		for (unsigned i = 0; i < 15; i++)
			if (states & (1u << i))
				n++;
		a->codecs = n;
		a->init_ok = n > 0;
		ksnprintf(a->note, sizeof(a->note), "%u codec%s, no PCM path yet", n, n == 1 ? "" : "s");
		return a->init_ok;
	}

	ksnprintf(a->note, sizeof(a->note), "not a supported audio controller");
	return false;
}
