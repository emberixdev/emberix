/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The desktop's text font: the generated table, the metrics, and the antialiasing.
 *
 * The font is rendered at build time from a real typeface, so what is checked here is that the
 * table is internally consistent, that the measurements match the advances, and that drawing
 * really produces soft edges instead of a bitmap stamp.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/gui/text.h"
#include "../kernel/gui/font_ui.h"
#include "harness.h"

#define W 200
#define H 40

static uint32_t px[W * H];
static struct surface s;

static void reset(void)
{
	for (int i = 0; i < W * H; i++)
		px[i] = 0;
	surf_init(&s, px, W, H, W);
}

static int ink_pixels(void)
{
	int n = 0;
	for (int i = 0; i < W * H; i++)
		if (px[i])
			n++;
	return n;
}

int main(void)
{
	/* the table: every printable ASCII character, in order, with sane boxes */
	CHECK(font_ui.first == 0x20);
	CHECK(font_ui.count == 95);
	CHECK(font_ui.pixels == 13);
	CHECK(font_ui.ascent == 13);
	CHECK(font_ui.line_height == font_ui.ascent + font_ui.descent);
	int bad = 0, blank = 0;
	for (uint32_t i = 0; i < font_ui.count; i++) {
		const struct font_ui_glyph *g = &font_ui.glyphs[i];
		if (g->code != font_ui.first + i)
			bad++;
		if (g->width == 0 && g->height == 0)
			blank++;
		else if (g->offset + (uint32_t)g->width * (uint32_t)g->height > 8192)
			bad++;
		if (g->advance == 0)
			bad++;
	}
	CHECK(bad == 0);
	CHECK(blank == 1);                      /* the space, and only the space */

	/* proportional: an i is narrow, an m is wide, and the space carries no ink */
	const struct font_ui_glyph *gi = &font_ui.glyphs['i' - 0x20];
	const struct font_ui_glyph *gm = &font_ui.glyphs['m' - 0x20];
	const struct font_ui_glyph *gs = &font_ui.glyphs[' ' - 0x20];
	CHECK(gi->advance < gm->advance);
	CHECK(gs->width == 0);
	CHECK(gs->advance > 0);

	/* measurements follow the advances */
	CHECK(font_text_width("Hello", 5) ==
	      font_ui.glyphs['H' - 0x20].advance + font_ui.glyphs['e' - 0x20].advance +
	      font_ui.glyphs['l' - 0x20].advance + font_ui.glyphs['l' - 0x20].advance +
	      font_ui.glyphs['o' - 0x20].advance);
	CHECK(font_text_width("", 0) == 0);
	CHECK(font_text_width(NULL, 3) == 0);
	CHECK(font_text_width("iiii", 4) < font_text_width("mmmm", 4));
	/* a character outside the table is skipped, not drawn as garbage */
	CHECK(font_text_width("\x01", 1) == 0);
	CHECK(font_text_line_height() == 17);
	CHECK(font_text_ascent() == 13);

	/* fitting a string to a width never splits a glyph that would not fit */
	int w3 = font_text_width("abc", 3);
	CHECK(font_text_len_fit("abc", 3, w3) == 3);
	CHECK(font_text_len_fit("abc", 3, w3 - 1) == 2);
	CHECK(font_text_len_fit("abc", 3, 0) == 0);
	CHECK(font_text_len_fit("abc", 3, 1000) == 3);

	/* drawing: ink where it should be, none where it should not */
	reset();
	int end = font_text_draw(&s, 2, 2, "A", 1, 0xFFFFFF);
	CHECK(end > 2);
	CHECK(ink_pixels() > 20);
	CHECK(px[0] == 0);                                  /* the corner stays clear */
	CHECK(px[(size_t)(H - 1) * W + (W - 1)] == 0);      /* and so does the far corner */

	/* the antialiasing: an 'A' has several levels of coverage, not one */
	int levels[9];
	memset(levels, 0, sizeof(levels));
	for (int i = 0; i < W * H; i++)
		if (px[i])
			levels[(px[i] & 0xFF) / 32]++;
	int distinct = 0;
	for (int i = 0; i < 9; i++)
		if (levels[i])
			distinct++;
	CHECK(distinct >= 4);

	/* clipping: text at the edge of the surface cannot write outside it */
	reset();
	surf_clip_set(&s, 0, 0, 5, 5);
	(void)font_text_draw(&s, 0, 0, "Hello", 5, 0xFFFFFF);
	int outside = 0;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			if ((x >= 5 || y >= 5) && px[(size_t)y * W + x])
				outside++;
	CHECK(outside == 0);
	surf_clip_reset(&s);

	/* the colour is the theme's: the same glyph in red is red */
	reset();
	(void)font_text_draw(&s, 0, 0, "o", 1, 0xFF0000);
	int reddish = 0;
	for (int i = 0; i < W * H; i++)
		if (px[i] && (px[i] >> 16) > ((px[i] >> 8) & 0xFF))
			reddish++;
	CHECK(reddish > 5);

	/* a whole line of text stays inside the line height */
	reset();
	(void)font_text_draw(&s, 0, 0, "Hearth shell, Emberix 0.5.0-m5", 30, 0xFFFFFF);
	int below = 0;
	for (int y = font_text_line_height(); y < H; y++)
		for (int x = 0; x < W; x++)
			if (px[(size_t)y * W + x])
				below++;
	CHECK(below == 0);

	/* a bad argument draws nothing and does not crash */
	reset();
	CHECK(font_text_draw(NULL, 0, 0, "x", 1, 0xFFFFFF) == 0);
	CHECK(font_text_draw(&s, 0, 0, NULL, 1, 0xFFFFFF) == 0);
	CHECK(ink_pixels() == 0);

	TEST_DONE();
}
