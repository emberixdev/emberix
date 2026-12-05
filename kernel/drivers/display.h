/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The display driver: the thing that decides how many pixels the desktop gets.
 *
 * Today the firmware's VBE mode is what the desktop draws into, and changing it means asking
 * the card again. The one family this code can ask is QEMU's: the standard VGA adapter and the
 * bochs-display both answer the "Bochs VBE extensions" register pair at 0x1CE/0x1CF - write a
 * register index to 0x1CE and its value to 0x1CF, and register 4 enables a mode described by
 * registers 1 to 3. That is what makes a resolution change possible in a guest with no native
 * driver, and it is the same protocol Windows and Linux use for these cards.
 *
 * Every other card, including the T460's Intel HD 520, falls back to the generic driver: the
 * firmware's mode is kept as it is, and the system says so instead of pretending it set one.
 * The Intel iGPU needs a modesetting driver built from Intel's public register documentation,
 * which is a project of its own and cannot be tested here without the machine; the honest
 * statement is that it is not written yet.
 *
 * All port access goes through `struct dispi_io`, so the host tests drive a fake card that can
 * accept a mode, refuse one, lie about what it set, or not be there at all.
 */
#ifndef DRIVERS_DISPLAY_H
#define DRIVERS_DISPLAY_H

#include <emberix/types.h>
#include "../core/pci.h"

#define DISPLAY_NAME_MAX 24

enum display_kind {
	DISPLAY_NONE = 0,      /* no framebuffer at all */
	DISPLAY_GENERIC,       /* the firmware's mode, kept as it is */
	DISPLAY_BOCHS,         /* the QEMU/bochs VBE extensions: mode setting works */
};

struct dispi_io {
	uint16_t (*in16)(void *ctx, uint16_t port);
	void (*out16)(void *ctx, uint16_t port, uint16_t value);
	void *ctx;
};

struct display_mode {
	int width, height;
	unsigned bpp;
	uint32_t base;         /* the linear framebuffer, physical */
	uint32_t pitch;        /* bytes per row */
};

struct display {
	enum display_kind kind;
	const struct dispi_io *io;   /* the port pair the probe used, kept for the mode set */
	char name[DISPLAY_NAME_MAX + 1];
	uint16_t dispi_id;     /* the extensions' version id, 0 when absent */
	bool can_set_mode;
	struct display_mode cur;
};

/* Probes the extensions, then falls back to the generic driver when `vga` says a card exists.
 * `vga` may be NULL. */
bool display_probe(struct display *d, const struct dispi_io *io, const struct pci_device *vga,
		   const struct display_mode *firmware);
/* Sets a 32 bpp linear mode and reads it back. False when the card is absent, refused the mode,
 * or answered with a different size - and then `d->cur` is left exactly as it was. */
bool display_set_mode(struct display *d, int w, int h);
/* "1024x768" -> 1024, 768. Bounded: 320..1920 by 200..1200. */
bool display_parse_mode(const char *text, int *w, int *h);
const struct dispi_io *dispi_hardware_io(void);
#endif
