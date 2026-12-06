/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Linear-framebuffer text console, 8x16 cells, 32 bpp only.
 * Scrolls by moving pixel rows inside the framebuffer.
 * Known gap (Milestone 2): framebuffer is not yet mapped write-combining
 * and there is no RAM shadow buffer, so scrolling is bounded by VRAM speed.
 */
#include <kernel.h>
#include "fbcon.h"

#define CW 8
#define CH 16

static struct {
	volatile uint8_t *base;
	uint32_t pitch, width, height;
	uint8_t rp, rs, gp, gs, bp, bs;
	uint32_t cols, rows, cx, cy;
	uint32_t top;         /* first pixel row of the grid: the band above belongs to the system */
	uint32_t fg, bg;      /* already packed to native pixel format */
	bool active;
} fb;

static uint32_t pack(uint32_t rgb)
{
	uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
	uint32_t px = 0;
	if (fb.rs) px |= (r >> (8 - fb.rs)) << fb.rp;
	if (fb.gs) px |= (g >> (8 - fb.gs)) << fb.gp;
	if (fb.bs) px |= (b >> (8 - fb.bs)) << fb.bp;
	return px;
}

bool fbcon_init(const struct eb_framebuffer *f)
{
	if (!f->base || f->bpp != 32 || f->width < 8 * CW || f->height < 4 * CH)
		return false;
	if (f->pitch < f->width * 4 || f->red_size > 8 || f->green_size > 8 || f->blue_size > 8)
		return false;
	if ((uint64_t)f->pitch * f->height > f->size && f->size != 0)
		return false;
	fb.base = (volatile uint8_t *)(uintptr_t)f->base;
	fb.pitch = f->pitch;
	fb.width = f->width;
	fb.height = f->height;
	fb.rp = f->red_pos;   fb.rs = f->red_size;
	fb.gp = f->green_pos; fb.gs = f->green_size;
	fb.bp = f->blue_pos;  fb.bs = f->blue_size;
	fb.cols = f->width / CW;
	fb.top = 0;
	fb.rows = f->height / CH;
	fb.active = true;
	fbcon_set_color(COL_FG, COL_BG);
	fbcon_clear();
	return true;
}

bool fbcon_active(void) { return fb.active; }

uint32_t *fbcon_framebuffer(int *w, int *h, int *pitch)
{
	if (!fb.active)
		return NULL;
	if (w)
		*w = (int)fb.width;
	if (h)
		*h = (int)fb.height;
	if (pitch)
		*pitch = (int)fb.pitch;
	return (uint32_t *)(uintptr_t)fb.base;
}

void fbcon_set_color(uint32_t fg, uint32_t bg)
{
	if (!fb.active)
		return;
	fb.fg = pack(fg);
	fb.bg = pack(bg);
}

static void fill_rows(uint32_t y0, uint32_t y1, uint32_t px)
{
	for (uint32_t y = y0; y < y1; y++) {
		volatile uint32_t *row = (volatile uint32_t *)(fb.base + (uint64_t)y * fb.pitch);
		for (uint32_t x = 0; x < fb.width; x++)
			row[x] = px;
	}
}

unsigned fbcon_rows(void) { return fb.active ? fb.rows : 0; }
unsigned fbcon_top(void) { return fb.active ? fb.top : 0; }

void fbcon_clear(void)
{
	if (!fb.active)
		return;
	fill_rows(fb.top, fb.height, fb.bg);
	fb.cx = fb.cy = 0;
}

static void scroll(void)
{
	uint64_t row_bytes = (uint64_t)fb.pitch * CH;
	uint64_t keep = row_bytes * (fb.rows - 1);
	uint8_t *grid = (uint8_t *)fb.base + (uint64_t)fb.top * fb.pitch;
	memmove((void *)grid, (const void *)(grid + row_bytes), keep);
	fill_rows(fb.top + (fb.rows - 1) * CH, fb.top + fb.rows * CH, fb.bg);
	fb.cy = fb.rows - 1;
}

static void draw_glyph(uint32_t col, uint32_t row, char c)
{
	unsigned idx = (unsigned char)c;
	if (idx < 32 || idx > 126)
		idx = '?';
	const uint8_t *g = font8x16[idx - 32];
	for (uint32_t y = 0; y < CH; y++) {
		volatile uint32_t *p = (volatile uint32_t *)(fb.base +
			(uint64_t)(fb.top + row * CH + y) * fb.pitch) + col * CW;
		uint8_t bits = g[y];
		for (uint32_t x = 0; x < CW; x++)
			p[x] = (bits & (0x80 >> x)) ? fb.fg : fb.bg;
	}
}

/*
 * Reserve the top `px` pixels for the system's own band: the grid starts below it, scrolls inside
 * what is left, and never draws over it. Rounded down to whole cells, and the screen keeps at
 * least four rows so a bad number cannot make the console unusable. Returns the rows left.
 */
unsigned fbcon_set_top(unsigned px)
{
	if (!fb.active)
		return 0;
	uint32_t top = (px / CH) * CH;
	uint32_t room = fb.height - top;
	if (room < 4 * CH) {
		top = 0;
		room = fb.height;
	}
	fb.top = top;
	fb.rows = room / CH;
	fb.cx = fb.cy = 0;
	fbcon_clear();
	return fb.rows;
}

void fbcon_putc(char c)
{
	if (!fb.active)
		return;
	switch (c) {
	case '\n': fb.cx = 0; fb.cy++; break;
	case '\r': fb.cx = 0; break;
	case '\b': if (fb.cx) fb.cx--; break;
	case '\t': fb.cx = (fb.cx + 8) & ~7u; break;
	default:
		if (fb.cx >= fb.cols) { fb.cx = 0; fb.cy++; }
		if (fb.cy >= fb.rows) scroll();
		draw_glyph(fb.cx, fb.cy, c);
		fb.cx++;
	}
	if (fb.cx >= fb.cols && c != '\n' && c != '\r') { /* wrap lazily on next glyph */ }
	if (fb.cy >= fb.rows)
		scroll();
}
