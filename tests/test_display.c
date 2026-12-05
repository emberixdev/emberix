/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The display driver against a fake Bochs VBE card: it probes, it sets a mode, it refuses a mode
 * the card does not take, and it leaves the old mode alone when it does. Also the mode text.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/drivers/display.h"
#include "harness.h"

struct fake_card {
	uint16_t reg[16];
	uint16_t index;
	bool read_only;         /* a card that ignores the mode registers */
	bool refuse_enable;     /* accepts the numbers but never says enabled */
	unsigned writes;
};

static struct fake_card card;

static uint16_t card_in16(void *ctx, uint16_t port)
{
	(void)ctx;
	if (port != 0x1CFu)
		return 0xFFFFu;
	return card.reg[card.index & 0xFu];
}

static void card_out16(void *ctx, uint16_t port, uint16_t value)
{
	(void)ctx;
	if (port == 0x1CEu) {
		card.index = value;
		return;
	}
	if (port != 0x1CFu)
		return;
	card.writes++;
	if (card.read_only)
		return;
	if ((card.index & 0xFu) == 4u && card.refuse_enable)
		return;
	card.reg[card.index & 0xFu] = value;
}

static const struct dispi_io fake = { card_in16, card_out16, NULL };

int main(void)
{
	struct display d;
	struct display_mode fw;
	memset(&fw, 0, sizeof(fw));
	fw.width = 800;
	fw.height = 600;
	fw.bpp = 32;
	fw.base = 0xFD000000u;
	fw.pitch = 800 * 4;

	/* a card with the extensions at version 0xB0C5 */
	memset(&card, 0, sizeof(card));
	card.reg[0] = 0xB0C5;
	CHECK(display_probe(&d, &fake, NULL, &fw));
	CHECK(d.kind == DISPLAY_BOCHS);
	CHECK(d.can_set_mode);
	CHECK(d.dispi_id == 0xB0C5);
	CHECK(strcmp(d.name, "bochs-vbe") == 0);
	CHECK(d.cur.width == 800 && d.cur.height == 600);
	CHECK(d.cur.base == 0xFD000000u);

	/* setting a mode: the card takes it, and the driver reads it back */
	CHECK(display_set_mode(&d, 1024, 768));
	CHECK(d.cur.width == 1024 && d.cur.height == 768);
	CHECK(d.cur.pitch == 1024u * 4u);
	CHECK(d.cur.base == 0xFD000000u);
	CHECK(card.reg[4] & 0x1u);            /* enabled */
	CHECK(card.reg[4] & 0x40u);           /* linear framebuffer */

	/* a mode the card will not take leaves the current mode exactly as it was */
	struct display_mode before = d.cur;
	card.read_only = true;
	CHECK(!display_set_mode(&d, 640, 480));
	CHECK(d.cur.width == before.width && d.cur.height == before.height);
	card.read_only = false;
	card.reg[4] = 0;                      /* the card is not enabled now */
	card.refuse_enable = true;
	CHECK(!display_set_mode(&d, 1280, 1024));
	CHECK(d.cur.width == before.width && d.cur.height == before.height);
	card.refuse_enable = false;

	/* sizes outside what this driver offers are refused before any port is touched */
	unsigned writes = card.writes;
	CHECK(!display_set_mode(&d, 100, 100));
	CHECK(!display_set_mode(&d, 4096, 4096));
	CHECK(card.writes == writes);

	/* no extensions, but a card: the generic driver keeps the firmware's mode */
	memset(&card, 0, sizeof(card));
	card.reg[0] = 0xFFFF;
	struct pci_device vga;
	memset(&vga, 0, sizeof(vga));
	vga.vendor = 0x8086;
	vga.device = 0x1234;
	vga.class_code = 0x03;
	vga.bar[0] = 0xFD000000u;
	CHECK(display_probe(&d, &fake, &vga, &fw));
	CHECK(d.kind == DISPLAY_GENERIC);
	CHECK(!d.can_set_mode);
	CHECK(d.cur.width == 800);
	CHECK(!display_set_mode(&d, 1024, 768));

	/* no extensions and no card: nothing to drive */
	CHECK(!display_probe(&d, &fake, NULL, &fw));
	CHECK(d.kind == DISPLAY_NONE);

	/* the mode text */
	int w = 0, h = 0;
	CHECK(display_parse_mode("1024x768", &w, &h) && w == 1024 && h == 768);
	CHECK(display_parse_mode("800X600", &w, &h) && w == 800 && h == 600);
	CHECK(!display_parse_mode("1024", &w, &h));
	CHECK(!display_parse_mode("1024x", &w, &h));
	CHECK(!display_parse_mode("x768", &w, &h));
	CHECK(!display_parse_mode("1024x768x2", &w, &h));
	CHECK(!display_parse_mode("100x100", &w, &h));
	CHECK(!display_parse_mode("4000x3000", &w, &h));
	CHECK(!display_parse_mode("1024x768 ", &w, &h));
	CHECK(!display_parse_mode("", &w, &h));
	CHECK(!display_parse_mode("10a4x768", &w, &h));
	TEST_DONE();
}
