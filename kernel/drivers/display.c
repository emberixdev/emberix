/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "display.h"

/* The Bochs VBE extensions' registers, by index at port 0x1CE. */
#define VBE_DISPI_INDEX_ID      0x0
#define VBE_DISPI_INDEX_XRES    0x1
#define VBE_DISPI_INDEX_YRES    0x2
#define VBE_DISPI_INDEX_BPP     0x3
#define VBE_DISPI_INDEX_ENABLE  0x4
#define VBE_DISPI_INDEX_BANK    0x5
#define VBE_DISPI_INDEX_VIRT_W  0x6
#define VBE_DISPI_INDEX_VIRT_H  0x7
#define VBE_DISPI_INDEX_X_OFF   0x8
#define VBE_DISPI_INDEX_Y_OFF   0x9

#define VBE_DISPI_DISABLED   0x00
#define VBE_DISPI_ENABLED    0x01
#define VBE_DISPI_LFB_ENABLED 0x40
#define VBE_DISPI_NOCLEARMEM 0x80

#define DISPI_PORT_INDEX 0x1CEu
#define DISPI_PORT_DATA  0x1CFu

/* The versions of the extensions that exist: 0xB0C0 up to 0xB0C5. */
#define DISPI_ID_MIN 0xB0C0u
#define DISPI_ID_MAX 0xB0C5u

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

static const struct dispi_io hardware = { hw_in16, hw_out16, NULL };

const struct dispi_io *dispi_hardware_io(void)
{
	return &hardware;
}

static uint16_t dispi_read(const struct dispi_io *io, uint16_t index)
{
	io->out16(io->ctx, DISPI_PORT_INDEX, index);
	return io->in16(io->ctx, DISPI_PORT_DATA);
}

static void dispi_write(const struct dispi_io *io, uint16_t index, uint16_t value)
{
	io->out16(io->ctx, DISPI_PORT_INDEX, index);
	io->out16(io->ctx, DISPI_PORT_DATA, value);
}

bool display_probe(struct display *d, const struct dispi_io *io, const struct pci_device *vga,
		   const struct display_mode *firmware)
{
	if (!d)
		return false;
	memset(d, 0, sizeof(*d));
	d->kind = DISPLAY_NONE;
	if (firmware && firmware->width > 0 && firmware->base)
		d->cur = *firmware;
	if (io && io->in16 && io->out16) {
		d->io = io;
		uint16_t id = dispi_read(io, VBE_DISPI_INDEX_ID);
		if (id >= DISPI_ID_MIN && id <= DISPI_ID_MAX) {
			d->kind = DISPLAY_BOCHS;
			d->dispi_id = id;
			d->can_set_mode = true;
			ksnprintf(d->name, sizeof(d->name), "bochs-vbe");
			/* the extensions can report the mode they are in; keep it as the current
			 * one when the firmware did not tell us */
			if (!d->cur.width) {
				d->cur.width = (int)dispi_read(io, VBE_DISPI_INDEX_XRES);
				d->cur.height = (int)dispi_read(io, VBE_DISPI_INDEX_YRES);
				d->cur.bpp = dispi_read(io, VBE_DISPI_INDEX_BPP);
				d->cur.pitch = (uint32_t)d->cur.width * 4u;
			}
			if (!d->cur.base && vga)
				d->cur.base = pci_bar_mmio(vga, 0);
			return true;
		}
	}
	if (vga) {
		d->kind = DISPLAY_GENERIC;
		d->can_set_mode = false;
		ksnprintf(d->name, sizeof(d->name), "generic-vga");
		return d->cur.width > 0;
	}
	return false;
}

bool display_parse_mode(const char *text, int *w, int *h)
{
	if (!text || !w || !h)
		return false;
	int x = 0, y = 0;
	size_t i = 0;
	unsigned digits = 0;
	while (text[i] >= '0' && text[i] <= '9') {
		x = x * 10 + (text[i] - '0');
		if (++digits > 5 || x > 4000)
			return false;
		i++;
	}
	if (!digits || (text[i] != 'x' && text[i] != 'X'))
		return false;
	i++;
	digits = 0;
	while (text[i] >= '0' && text[i] <= '9') {
		y = y * 10 + (text[i] - '0');
		if (++digits > 5 || y > 4000)
			return false;
		i++;
	}
	if (!digits || text[i] != '\0')
		return false;
	if (x < 320 || x > 1920 || y < 200 || y > 1200)
		return false;
	*w = x;
	*h = y;
	return true;
}

bool display_set_mode(struct display *d, int w, int h)
{
	if (!d || d->kind != DISPLAY_BOCHS || !d->can_set_mode)
		return false;
	if (w < 320 || w > 1920 || h < 200 || h > 1200)
		return false;
	const struct dispi_io *io = d->io ? d->io : dispi_hardware_io();
	if (d->dispi_id == 0)
		return false;
	struct display_mode want;
	want.width = w;
	want.height = h;
	want.bpp = 32;
	want.pitch = (uint32_t)w * 4u;
	want.base = d->cur.base;

	dispi_write(io, VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
	dispi_write(io, VBE_DISPI_INDEX_XRES, (uint16_t)w);
	dispi_write(io, VBE_DISPI_INDEX_YRES, (uint16_t)h);
	dispi_write(io, VBE_DISPI_INDEX_BPP, 32);
	dispi_write(io, VBE_DISPI_INDEX_VIRT_W, (uint16_t)w);
	dispi_write(io, VBE_DISPI_INDEX_VIRT_H, (uint16_t)h);
	dispi_write(io, VBE_DISPI_INDEX_X_OFF, 0);
	dispi_write(io, VBE_DISPI_INDEX_Y_OFF, 0);
	dispi_write(io, VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);

	/* read it back: a card that refused the mode says so, and the old mode stays current */
	uint16_t got_w = dispi_read(io, VBE_DISPI_INDEX_XRES);
	uint16_t got_h = dispi_read(io, VBE_DISPI_INDEX_YRES);
	uint16_t got_bpp = dispi_read(io, VBE_DISPI_INDEX_BPP);
	uint16_t en = dispi_read(io, VBE_DISPI_INDEX_ENABLE);
	if ((int)got_w != w || (int)got_h != h || got_bpp != 32 || !(en & VBE_DISPI_ENABLED))
		return false;
	d->cur = want;
	return true;
}
