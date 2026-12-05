/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Audio drivers: AC'97 and Intel HDA, the two QEMU emulates.
 *
 * As with the network cards, this is the part that can be checked without a sound stack: find
 * the controller, reset it, ask the codec who it is, and count the codecs that answered. The
 * register layouts are from the public AC'97 2.3 and Intel HDA specifications.
 *
 * There is no PCM path in this build: no stream descriptors, no buffer, no mixer settings, so
 * nothing plays a sound. The note this driver leaves says so, because a driver that only
 * initialises a codec and calls itself an audio driver would be misleading.
 */
#ifndef DRIVERS_AUDIO_H
#define DRIVERS_AUDIO_H

#include <emberix/types.h>
#include "../core/pci.h"

#define AUDIO_NAME_MAX 20

/* The AC'97 controller is I/O ported; HDA is memory mapped. A host test can fake either. */
struct audio_io {
	uint16_t (*in16)(void *ctx, uint16_t port);
	void (*out16)(void *ctx, uint16_t port, uint16_t value);
	uint32_t (*in32)(void *ctx, uint16_t port);
	void (*out32)(void *ctx, uint16_t port, uint32_t value);
	void *ctx;
	/* the AC'97 bus-master registers are byte wide */
	uint8_t (*in8)(void *ctx, uint16_t port);
	void (*out8)(void *ctx, uint16_t port, uint8_t value);
};

enum audio_kind { AUDIO_NONE = 0, AUDIO_AC97, AUDIO_HDA };

struct audio_device {
	enum audio_kind kind;
	char name[AUDIO_NAME_MAX + 1];
	uint16_t vendor_id;      /* what the codec said it is, 0 when it said nothing */
	uint16_t device_id;
	unsigned codecs;         /* how many codecs answered */
	bool init_ok;
	char note[48];
	uint16_t nam, nabm;      /* the AC'97 mixer and bus-master port bases */
};

bool audio_probe(struct audio_device *a, const struct pci_device *d, const struct audio_io *io);

/* Bring the codec's output stream up after a successful probe. False with the reason in
 * audio_note(). Polled, like the network ring: no interrupt vector. */
bool audio_start(struct audio_device *a);
/* True once a stream path is up and a buffer can be handed to it. */
bool audio_ready(void);
/* Play 16-bit mono samples at the codec's rate, waiting for the engine to finish. False with the
 * reason in audio_note(). */
bool audio_play(const int16_t *pcm, size_t samples);
/* What the last start or play decided, in words the shell can print as it stands. */
const char *audio_note(void);
const struct audio_io *audio_hardware_io(void);
#endif
