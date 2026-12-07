/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The desktop's text font: a proportional, antialiased glyph set generated at build time.
 *
 * tools/mkfont.py renders DejaVu Sans (Bitstream Vera license, see docs/THIRD_PARTY.md) at 13 px
 * into 8-bit coverage bitmaps and writes build/gen/font_ui.c. One byte per pixel of ink, so the
 * whole printable ASCII set is about 5.5 KB; the renderer multiplies the destination colour by
 * the coverage, which is what makes the text smooth in any theme colour.
 *
 * Glyph placement: a glyph's ink box starts at (x + left, y + top) where y is the top of the
 * line box, and advancing x by `advance` moves to the next glyph.
 */
#ifndef GUI_FONT_UI_H
#define GUI_FONT_UI_H

#include <emberix/types.h>

struct font_ui_glyph {
	uint32_t code;         /* the character */
	uint32_t offset;       /* into the coverage array; 0 with width 0 means no ink */
	uint8_t width;         /* ink box width in pixels */
	uint8_t height;
	int8_t left;           /* ink box left, from the pen position */
	int8_t top;            /* ink box top, from the top of the line box */
	uint8_t advance;       /* pen movement */
};

struct font_ui {
	const uint8_t *coverage;
	const struct font_ui_glyph *glyphs;
	uint32_t first;
	uint32_t count;
	int ascent;
	int descent;
	int line_height;
	int pixels;
};

extern const struct font_ui font_ui;     /* DejaVu Sans: buttons, titles, the taskbar */
extern const struct font_ui font_bold;   /* DejaVu Sans Bold: titles, dialogs */
extern const struct font_ui font_bold_italic;  /* DejaVu Sans Bold Oblique: the start button */
extern const struct font_ui font_mono;   /* DejaVu Sans Mono: window text, so columns line up */
extern const struct font_ui font_small;  /* DejaVu Sans at 11 px: the small print, hints */
extern const struct font_ui font_title;  /* DejaVu Sans Bold at 17 px: window and dialog titles */

#endif
