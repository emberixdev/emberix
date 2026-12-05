/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "controls.h"
#include "text.h"
#include "font_ui.h"

/* The control palette: Luna's, not the window theme's. A window's frame follows the desktop's
 * colours, and the things inside it look like Windows controls in every theme, which is what a
 * program written for Windows expects to draw itself into. */
#define C_TEXT        0x1A1E24u
#define C_TEXT_DIM    0x8A919Bu
#define C_EDGE        0x8A919Bu
#define C_FACE_HI     0xF7F8FAu
#define C_FACE_LO     0xD8DCE2u
#define C_HOVER_HI    0xEDF7FEu
#define C_HOVER_LO    0xC6E3F8u
#define C_HOVER_EDGE  0x3C7FB1u
#define C_PRESS_HI    0xC2D8ECu
#define C_PRESS_LO    0xA9C6E0u
#define C_FIELD_BG    0xFFFFFFu
#define C_FIELD_EDGE  0x7C848Eu
#define C_FIELD_IN    0xD6DAE0u
#define C_ACCENT      0x1E5F9Eu
#define C_MENU_EDGE   0x8A919Bu
#define C_MENU_HOVER  0xC2E1F7u
#define C_SEP         0xC9CED5u

static int tlen(const char *t)
{
	int n = 0;
	if (t)
		while (t[n])
			n++;
	return n;
}

int ui_button_height(void)
{
	return UI_ROW_H + 2;
}

int ui_button_width(const char *label)
{
	return fnt_width(&font_ui, label, (size_t)tlen(label)) + 22;
}

void ui_button(struct surface *s, int x, int y, int w, int h, const char *label, unsigned state)
{
	if (!s || w < 6 || h < 6)
		return;
	uint32_t hi = C_FACE_HI, lo = C_FACE_LO, edge = C_EDGE, text = C_TEXT;
	switch (state) {
	case UI_BTN_HOVER:
		hi = C_HOVER_HI;
		lo = C_HOVER_LO;
		edge = C_HOVER_EDGE;
		break;
	case UI_BTN_PRESSED:
		hi = C_PRESS_HI;
		lo = C_PRESS_LO;
		edge = C_HOVER_EDGE;
		break;
	case UI_BTN_DISABLED:
		hi = 0xEFF1F4u;
		lo = 0xE3E6EBu;
		edge = 0xB7BDC5u;
		text = C_TEXT_DIM;
		break;
	default:
		break;
	}
	/* the border, then the face inside it, then a gloss over the top half */
	gui_round_rect(s, x, y, w, h, 4, edge, edge, 255, GUI_CORNER_ALL);
	gui_round_rect(s, x + 1, y + 1, w - 2, h - 2, 3, hi, lo, 255, GUI_CORNER_ALL);
	int gloss = (h - 2) / 2;
	for (int gy = 0; gy < gloss; gy++) {
		unsigned a = (unsigned)((72u * (unsigned)(gloss - gy)) / (unsigned)gloss);
		if (a)
			gui_blend_rect(s, x + 2, y + 1 + gy, w - 4, 1, 0xFFFFFFu, a);
	}
	gui_hline(s, x + 2, y + 1, w - 4, gui_mix(hi, 0xFFFFFFu, 3, 4));
	gui_hline(s, x + 2, y + h - 2, w - 4, gui_mix(lo, 0x000000u, 1, 6));

	int off = state == UI_BTN_PRESSED ? 1 : 0;
	int n = tlen(label);
	size_t fit = fnt_len_fit(&font_ui, label, (size_t)n, w - 8);
	int tw = fnt_width(&font_ui, label, fit);
	int tx = x + (w - tw) / 2 + off;
	int ty = y + (h - font_ui.line_height) / 2 + off;
	if (state == UI_BTN_DISABLED)
		fnt_draw(s, &font_ui, tx + 1, ty + 1, label, fit, 0xFFFFFFu);
	fnt_draw(s, &font_ui, tx, ty, label, fit, text);
}

int ui_textfield_height(void)
{
	return UI_ROW_H;
}

void ui_textfield(struct surface *s, int x, int y, int w, int h, const char *text, size_t len,
		  int caret, bool focused)
{
	if (!s || w < 6 || h < 6)
		return;
	if (!text)
		text = "";
	gui_fill_rect(s, x, y, w, h, C_FIELD_EDGE);
	gui_fill_rect(s, x + 1, y + 1, w - 2, h - 2, C_FIELD_BG);
	/* sunken: the shadow inside the top and left edges */
	gui_hline(s, x + 1, y + 1, w - 2, C_FIELD_IN);
	gui_vline(s, x + 1, y + 1, h - 2, C_FIELD_IN);

	int pad = 4;
	int room = w - 2 * pad;
	if (room < 4)
		room = 4;
	size_t n = 0;
	while (n < len && text[n])
		n++;
	/* show the tail of a value too long for the box, so the caret never scrolls out of it */
	size_t start = 0;
	while (start < n && fnt_width(&font_ui, text + start, n - start) > room)
		start++;
	int ty = y + (h - font_ui.line_height) / 2;
	size_t fit = fnt_len_fit(&font_ui, text + start, n - start, room);
	fnt_draw(s, &font_ui, x + pad, ty, text + start, fit, C_TEXT);
	if (focused && caret >= 0) {
		size_t c = (size_t)caret;
		if (c < start)
			c = start;
		if (c > n)
			c = n;
		int cx = x + pad + fnt_width(&font_ui, text + start, c - start);
		if (cx > x + w - 3)
			cx = x + w - 3;
		gui_vline(s, cx, ty + 1, font_ui.line_height - 2, C_TEXT);
	}
}

int ui_check_width(const char *label)
{
	return 19 + fnt_width(&font_ui, label, (size_t)tlen(label));
}

/* A tick, two strokes thick, so it reads as a tick and not a hairline. */
static void tick(struct surface *s, int x, int y)
{
	for (int d = 0; d < 2; d++) {
		gui_line(s, x + 3, y + 7 + d, x + 6, y + 10 + d, C_ACCENT);
		gui_line(s, x + 6, y + 10 + d, x + 11, y + 3 + d, C_ACCENT);
	}
}

void ui_checkbox(struct surface *s, int x, int y, const char *label, bool checked, bool hover)
{
	if (!s)
		return;
	int by = y + (UI_ROW_H - 15) / 2;
	gui_round_rect(s, x, by, 15, 15, 2, hover ? C_HOVER_EDGE : C_FIELD_EDGE,
		       hover ? C_HOVER_EDGE : C_FIELD_EDGE, 255, GUI_CORNER_ALL);
	gui_fill_rect(s, x + 1, by + 1, 13, 13, C_FIELD_BG);
	gui_hline(s, x + 1, by + 1, 13, C_FIELD_IN);
	gui_vline(s, x + 1, by + 1, 13, C_FIELD_IN);
	if (checked)
		tick(s, x + 1, by + 1);
	if (label) {
		int n = tlen(label);
		size_t fit = fnt_len_fit(&font_ui, label, (size_t)n, 400);
		fnt_draw(s, &font_ui, x + 19, y + (UI_ROW_H - font_ui.line_height) / 2, label, fit,
			 C_TEXT);
	}
}

void ui_radio(struct surface *s, int x, int y, const char *label, bool checked, bool hover)
{
	if (!s)
		return;
	int by = y + (UI_ROW_H - 15) / 2;
	uint32_t edge = hover ? C_HOVER_EDGE : C_FIELD_EDGE;
	/* a ring, a white well and the dot: circles from the rounded-rectangle primitive */
	gui_round_rect(s, x, by, 15, 15, 7, edge, edge, 255, GUI_CORNER_ALL);
	gui_round_rect(s, x + 1, by + 1, 13, 13, 6, C_FIELD_BG, C_FIELD_BG, 255, GUI_CORNER_ALL);
	gui_hline(s, x + 3, by + 1, 9, C_FIELD_IN);
	if (checked)
		gui_round_rect(s, x + 4, by + 4, 7, 7, 3, C_ACCENT, C_ACCENT, 255, GUI_CORNER_ALL);
	if (label) {
		int n = tlen(label);
		size_t fit = fnt_len_fit(&font_ui, label, (size_t)n, 400);
		fnt_draw(s, &font_ui, x + 19, y + (UI_ROW_H - font_ui.line_height) / 2, label, fit,
			 C_TEXT);
	}
}

void ui_groupbox(struct surface *s, int x, int y, int w, int h, const char *title, uint32_t bg)
{
	if (!s || w < 16 || h < 16)
		return;
	gui_round_rect(s, x, y, w, h, 5, C_SEP, C_SEP, 255, GUI_CORNER_ALL);
	gui_fill_rect(s, x + 1, y + 1, w - 2, h - 2, bg);
	if (title && title[0]) {
		int n = tlen(title);
		int tw = fnt_width(&font_bold, title, (size_t)n);
		int tx = x + 10;
		int ty = y + 1;
		/* the title sits in the border: clear a strip of it, then write the words in it */
		gui_fill_rect(s, tx - 3, ty - 1, tw + 6, font_bold.line_height + 1, bg);
		fnt_draw(s, &font_bold, tx, ty, title, (size_t)n, C_ACCENT);
	}
}

int ui_heading_height(void)
{
	return font_title.line_height;
}

void ui_heading(struct surface *s, int x, int y, const char *text)
{
	if (!s || !text)
		return;
	int n = tlen(text);
	size_t fit = fnt_len_fit(&font_title, text, (size_t)n, 600);
	fnt_draw(s, &font_title, x, y, text, fit, 0x22303Fu);
}

int ui_menubar_height(void)
{
	return UI_ROW_H;
}

static int menubar_item_x(const char *const *items, int i)
{
	int x = 0;
	for (int k = 0; k < i; k++)
		x += fnt_width(&font_ui, items[k], (size_t)tlen(items[k])) + 18;
	return x;
}

bool ui_menubar_item_rect(int x, int h, const char *const *items, int n, int i, int *bx, int *bw)
{
	(void)h;
	if (!items || i < 0 || i >= n)
		return false;
	int ix = x + menubar_item_x(items, i);
	int iw = fnt_width(&font_ui, items[i], (size_t)tlen(items[i])) + 18;
	if (bx)
		*bx = ix;
	if (bw)
		*bw = iw;
	return true;
}

void ui_menubar(struct surface *s, int x, int y, int w, const char *const *items, int n, int open)
{
	if (!s || w < 8)
		return;
	gui_fill_rect(s, x, y, w, UI_ROW_H, 0xE9ECF0u);
	gui_hline(s, x, y + UI_ROW_H - 1, w, C_SEP);
	int ix = x;
	for (int i = 0; i < n; i++) {
		int iw = fnt_width(&font_ui, items[i], (size_t)tlen(items[i])) + 18;
		bool lit = i == open;
		if (lit) {
			gui_fill_rect(s, ix + 1, y + 1, iw - 2, UI_ROW_H - 3, C_MENU_HOVER);
			gui_frame(s, ix + 1, y + 1, iw - 2, UI_ROW_H - 3, C_HOVER_EDGE);
		}
		fnt_draw(s, &font_ui, ix + 9, y + (UI_ROW_H - font_ui.line_height) / 2, items[i],
			 (size_t)tlen(items[i]), C_TEXT);
		ix += iw;
	}
}

int ui_menu_width(const char *const *items, int n)
{
	int w = 0;
	for (int i = 0; i < n; i++) {
		if (!items[i] || !items[i][0] || (items[i][0] == '-' && !items[i][1]))
			continue;
		int iw = fnt_width(&font_ui, items[i], (size_t)tlen(items[i])) + 40;
		if (iw > w)
			w = iw;
	}
	return w < 60 ? 60 : w;
}

int ui_menu(struct surface *s, int x, int y, int w, const char *const *items, int n, int hover)
{
	if (!s || !items || n <= 0 || w < 20)
		return 0;
	int h = 4;
	for (int i = 0; i < n; i++) {
		bool sep = !items[i] || (items[i][0] == '-' && !items[i][1]);
		h += sep ? 7 : UI_ROW_H;
	}
	/* a panel with a soft edge: the shadow, the white face, the 1 px border */
	gui_shadow(s, x, y, w, h, 4, 2, 70);
	gui_fill_rect(s, x, y, w, h, 0xFFFFFFu);
	gui_frame(s, x, y, w, h, C_MENU_EDGE);
	int cy = y + 2;
	for (int i = 0; i < n; i++) {
		bool sep = !items[i] || (items[i][0] == '-' && !items[i][1]);
		if (sep) {
			gui_hline(s, x + 6, cy + 3, w - 12, C_SEP);
			cy += 7;
			continue;
		}
		if (i == hover) {
			gui_fill_rect(s, x + 2, cy, w - 4, UI_ROW_H, C_MENU_HOVER);
			gui_frame(s, x + 2, cy, w - 4, UI_ROW_H, C_HOVER_EDGE);
		}
		fnt_draw(s, &font_ui, x + 22, cy + (UI_ROW_H - font_ui.line_height) / 2, items[i],
			 (size_t)tlen(items[i]), C_TEXT);
		cy += UI_ROW_H;
	}
	return h;
}
