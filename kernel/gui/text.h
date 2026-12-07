/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Text: the desktop's proportional antialiased font, drawn and measured.
 *
 * One glyph table (build/gen/font_ui.c, rendered from DejaVu Sans at build time) and one blit
 * that multiplies the destination colour by the glyph's coverage. Nothing is allocated, and the
 * cost is one multiply per pixel of ink, so a screenful of text is cheap enough to redraw on
 * every keystroke.
 */
#ifndef GUI_TEXT_H
#define GUI_TEXT_H

#include "surface.h"
#include "font_ui.h"

int font_text_width(const char *t, size_t len);
int font_text_line_height(void);
int font_text_ascent(void);
/* How many characters of `t` fit in `width` pixels. */
size_t font_text_len_fit(const char *t, size_t len, int width);
/* Draw at (x, y) with y at the top of the line box. Returns the pen x after the text. */
int font_text_draw(struct surface *s, int x, int y, const char *t, size_t len, uint32_t rgb);

/* The same, for any of the three fonts (font_ui, font_bold, font_mono). */
int fnt_width(const struct font_ui *f, const char *t, size_t len);
size_t fnt_len_fit(const struct font_ui *f, const char *t, size_t len, int width);
int fnt_draw(struct surface *s, const struct font_ui *f, int x, int y, const char *t,
	     size_t len, uint32_t rgb);
/* The same text turned a quarter turn counter-clockwise, reading bottom to top, starting at
 * y_bottom and walking up. Used by the taskbar when it is docked to a side. */
int fnt_draw_up(struct surface *s, const struct font_ui *f, int x, int y_bottom, const char *t,
		size_t len, uint32_t rgb);

#endif
