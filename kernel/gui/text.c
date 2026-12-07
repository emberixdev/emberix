/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "text.h"
#include "font_ui.h"

int font_text_line_height(void)
{
	return font_ui.line_height;
}

int font_text_ascent(void)
{
	return font_ui.ascent;
}

int font_text_width(const char *t, size_t len)
{
	return fnt_width(&font_ui, t, len);
}

int fnt_width(const struct font_ui *f, const char *t, size_t len)
{
	if (!t)
		return 0;
	int w = 0;
	for (size_t i = 0; i < len && t[i]; i++) {
		uint32_t code = (uint8_t)t[i];
		if (code < f->first || code >= f->first + f->count)
			continue;
		w += f->glyphs[code - f->first].advance;
	}
	return w;
}

size_t font_text_len_fit(const char *t, size_t len, int width)
{
	return fnt_len_fit(&font_ui, t, len, width);
}

size_t fnt_len_fit(const struct font_ui *f, const char *t, size_t len, int width)
{
	if (!t || width <= 0)
		return 0;
	int w = 0;
	size_t i = 0;
	for (; i < len && t[i]; i++) {
		uint32_t code = (uint8_t)t[i];
		int adv = 0;
		if (code >= f->first && code < f->first + f->count)
			adv = f->glyphs[code - f->first].advance;
		if (w + adv > width)
			break;
		w += adv;
	}
	return i;
}

int font_text_draw(struct surface *s, int x, int y, const char *t, size_t len, uint32_t rgb)
{
	return fnt_draw(s, &font_ui, x, y, t, len, rgb);
}

int fnt_draw(struct surface *s, const struct font_ui *f, int x, int y, const char *t,
	     size_t len, uint32_t rgb)
{
	if (!s || !t)
		return x;
	int pen = x;
	for (size_t i = 0; i < len && t[i]; i++) {
		uint32_t code = (uint8_t)t[i];
		if (code < f->first || code >= f->first + f->count)
			continue;
		const struct font_ui_glyph *g = &f->glyphs[code - f->first];
		if (g->width) {
			int gx = pen + g->left;
			int gy = y + g->top;
			for (int row = 0; row < g->height; row++) {
				int py = gy + row;
				if (py < s->cy0 || py >= s->cy1)
					continue;
				const uint8_t *src = f->coverage + g->offset +
						     (size_t)row * g->width;
				for (int col = 0; col < g->width; col++) {
					uint8_t a = src[col];
					if (!a)
						continue;
					int px = gx + col;
					if (px < s->cx0 || px >= s->cx1)
						continue;
					size_t at = (size_t)py * (size_t)s->pitch + (size_t)px;
					if (a == 255)
						s->px[at] = rgb;
					else
						s->px[at] = gui_mix(s->px[at], rgb, a, 255);
				}
			}
		}
		pen += g->advance;
	}
	return pen;
}

/* The same text turned a quarter turn counter-clockwise, reading bottom to top: the pen walks up
 * the screen and each glyph's rows become columns. A vertical taskbar has no room for a clock
 * laid out across it, and truncating the text would throw away the zone, so the clock is turned
 * instead. Returns the pen's y after the last glyph. */
int fnt_draw_up(struct surface *s, const struct font_ui *f, int x, int y_bottom,
		const char *t, size_t len, uint32_t rgb)
{
	if (!s || !t)
		return y_bottom;
	int pen = y_bottom;
	for (size_t i = 0; i < len && t[i]; i++) {
		uint32_t code = (uint8_t)t[i];
		if (code < f->first || code >= f->first + f->count)
			continue;
		const struct font_ui_glyph *g = &f->glyphs[code - f->first];
		if (g->width) {
			/* the ink box (width by height) becomes (height by width) */
			int gx = x + g->top;
			int gy = pen - (int)g->width - g->left;
			for (int row = 0; row < g->height; row++) {
				const uint8_t *src = f->coverage + g->offset + (size_t)row * g->width;
				for (int col = 0; col < g->width; col++) {
					uint8_t a = src[col];
					if (!a)
						continue;
					gui_paint_rect(s, gx + row, gy + (int)g->width - 1 - col, 1, 1,
						       rgb, a);
				}
			}
		}
		pen -= g->advance;
	}
	return pen;
}
