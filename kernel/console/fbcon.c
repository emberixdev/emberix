/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Linear-framebuffer text console, 8x16 cells, 32 bpp only.
 * Scrolls by moving pixel rows inside the framebuffer.
 * Known gap (Milestone 2): framebuffer is not yet mapped write-combining
 * and there is no RAM shadow buffer, so scrolling is bounded by VRAM speed.
 */
#include <kernel.h>
#include "../mm/heap.h"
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

/* The console's own copy of what it drew: one entry per cell, the character in the low byte and
 * a colour id in the high byte. Everything the console area shows comes from here, so a full
 * repaint is a loop over this array and nothing else. The geometry is the framebuffer's width and
 * height divided by the font's cell size - the same CW and CH every other line here uses, so
 * there is no second place for the cell size to live. */
#define FBCON_MAX_COLORS 8
static uint16_t *cells;          /* (colour << 8) | character; 0 is an untouched cell */
static uint32_t cells_cap;       /* how many cells the allocation holds */
static uint32_t pal_fg[FBCON_MAX_COLORS], pal_bg[FBCON_MAX_COLORS];
static unsigned pal_n;

static uint32_t pack(uint32_t rgb)
{
	uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
	uint32_t px = 0;
	if (fb.rs) px |= (r >> (8 - fb.rs)) << fb.rp;
	if (fb.gs) px |= (g >> (8 - fb.gs)) << fb.gp;
	if (fb.bs) px |= (b >> (8 - fb.bs)) << fb.bp;
	return px;
}

/* The cell store, sized to the geometry the framebuffer and the font give. It is reallocated
 * whenever the geometry changes, in either direction, because the store must never be bigger than
 * the grid it stores: a store that kept the capacity of an earlier, larger mode makes a
 * save/restore round trip put cells back that are not on this screen any more, and the screen
 * comes back different. Shrinking is cheap and a mode change is rare, so this sizes it exactly. */
static bool cells_reserve(uint32_t cols, uint32_t rows)
{
	uint32_t want = cols * rows;
	if (!want)
		return false;
	if (cells && want == cells_cap)
		return true;
	/* The heap is not ready when the console comes up, so this is tried again on the first
	 * write and on the first paint: a console with no cell store would draw the band and leave
	 * the grid empty, which is exactly what a screendump would show and no check would catch. */
	uint16_t *fresh = kmalloc((size_t)want * sizeof(uint16_t));
	if (!fresh)
		return false;
	uint32_t keep = cells_cap < want ? cells_cap : want;
	if (cells) {
		memcpy(fresh, cells, (size_t)keep * sizeof(uint16_t));
		kfree(cells);
	}
	if (want > keep)
		memset(fresh + keep, 0, (size_t)(want - keep) * sizeof(uint16_t));
	cells = fresh;
	cells_cap = want;
	return true;
}

/* The cell store is the console's for the life of the boot: it is what a repaint reads, so
 * dropping it while the shell still owns text on the screen would make the next paint draw an
 * empty grid. It is allocated once, here, and this is the only place that frees it. */
void fbcon_store_release(void)
{
	if (cells) {
		kfree(cells);
		cells = NULL;
		cells_cap = 0;
	}
}

size_t fbcon_store_bytes(void) { return (size_t)cells_cap * sizeof(uint16_t); }

/* A snapshot of everything the console owns, so a check can borrow the console and hand it back
 * with the screen exactly as it was. The grid is state a person is looking at; a self-test that
 * wipes it is destroying the thing it is meant to be inspecting. */
bool fbcon_save(struct fbcon_saved *s)
{
	if (!s)
		return false;
	s->cells = NULL;
	s->bytes = fbcon_store_bytes();
	if (s->bytes) {
		s->cells = kmalloc(s->bytes);
		if (!s->cells)
			return false;
		memcpy(s->cells, cells, s->bytes);
	}
	s->cx = fb.cx;
	s->cy = fb.cy;
	s->top = fb.top;
	s->rows = fb.rows;
	return true;
}

bool fbcon_restore(struct fbcon_saved *s)
{
	if (!s)
		return false;
	fb.top = s->top;
	fb.rows = s->rows;
	fb.cx = s->cx;
	fb.cy = s->cy;
	if (s->cells) {
		(void)cells_reserve(fb.cols, fb.rows);
		if (cells && cells_cap * sizeof(uint16_t) >= s->bytes)
			memcpy(cells, s->cells, s->bytes);
	}
	fbcon_paint();
	return true;
}

void fbcon_saved_free(struct fbcon_saved *s)
{
	if (s && s->cells) {
		kfree(s->cells);
		s->cells = NULL;
		s->bytes = 0;
	}
}

const uint16_t *fbcon_store_cells(void) { return cells; }

/* The colour id for the colours the console is drawing with now, added to the palette the first
 * time it is seen. A cell stores the id, so a repaint needs no colour state of its own. */
static unsigned pal_use(void)
{
	for (unsigned i = 0; i < pal_n; i++)
		if (pal_fg[i] == fb.fg && pal_bg[i] == fb.bg)
			return i;
	if (pal_n < FBCON_MAX_COLORS) {
		pal_fg[pal_n] = fb.fg;
		pal_bg[pal_n] = fb.bg;
		pal_n++;
		return pal_n - 1;
	}
	return 0;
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
	pal_n = 0;
	(void)cells_reserve(fb.cols, fb.rows);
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
	if (cells)
		memset(cells, 0, (size_t)fb.cols * fb.rows * sizeof(uint16_t));
	fb.cx = fb.cy = 0;
}

static void scroll(void)
{
	uint64_t row_bytes = (uint64_t)fb.pitch * CH;
	uint64_t keep = row_bytes * (fb.rows - 1);
	uint8_t *grid = (uint8_t *)fb.base + (uint64_t)fb.top * fb.pitch;
	memmove((void *)grid, (const void *)(grid + row_bytes), keep);
	fill_rows(fb.top + (fb.rows - 1) * CH, fb.top + fb.rows * CH, fb.bg);
	if (cells) {
		memmove(cells, cells + fb.cols, (size_t)fb.cols * (fb.rows - 1) * sizeof(uint16_t));
		memset(cells + (size_t)fb.cols * (fb.rows - 1), 0,
		       (size_t)fb.cols * sizeof(uint16_t));
	}
	fb.cy = fb.rows - 1;
}

static void draw_glyph_in(uint32_t col, uint32_t row, char c, uint32_t fg, uint32_t bg)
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
			p[x] = (bits & (0x80 >> x)) ? fg : bg;
	}
}

static void draw_glyph(uint32_t col, uint32_t row, char c)
{
	draw_glyph_in(col, row, c, fb.fg, fb.bg);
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
	/* Asking for the top that is already reserved is not a reason to wipe the grid. The band is
	 * redrawn on every paint, and a clear here threw away the program's text each time the
	 * console was repainted - the screen came back with the band and an empty grid. */
	if (top == fb.top && fb.rows == room / CH)
		return fb.rows;
	fb.top = top;
	fb.rows = room / CH;
	fb.cx = fb.cy = 0;
	(void)cells_reserve(fb.cols, fb.rows);
	fbcon_clear();
	return fb.rows;
}

/* Repaint the whole console area from the cell store: the background first, then every cell that
 * has something in it. This is the only way the console area is filled in one pass; anything that
 * needs the console to appear takes this route, so what is on the screen is what the buffer says. */
void fbcon_paint(void)
{
	if (!fb.active)
		return;
	(void)cells_reserve(fb.cols, fb.rows);
	fill_rows(fb.top, fb.height, fb.bg);
	if (!cells)
		return;
	for (uint32_t row = 0; row < fb.rows; row++)
		for (uint32_t col = 0; col < fb.cols; col++) {
			uint16_t cell = cells[(size_t)row * fb.cols + col];
			if (!cell)
				continue;
			unsigned colour = (cell >> 8) & 0xFF;
			if (colour >= pal_n)
				colour = 0;
			draw_glyph_in(col, row, (char)(cell & 0xFF), pal_fg[colour],
				      pal_bg[colour]);
		}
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
		(void)cells_reserve(fb.cols, fb.rows);
		if (cells && fb.cx < fb.cols && fb.cy < fb.rows)
			cells[(size_t)fb.cy * fb.cols + fb.cx] =
				(uint16_t)((pal_use() << 8) | (uint8_t)c);
		draw_glyph(fb.cx, fb.cy, c);
		fb.cx++;
	}
	if (fb.cx >= fb.cols && c != '\n' && c != '\r') { /* wrap lazily on next glyph */ }
	if (fb.cy >= fb.rows)
		scroll();
}

/* One cell, written into the store and drawn: the console area still has one writer, and this is
 * part of it. The chooser needs it for a pointer that is a cell rather than a poke at pixels. */
void fbcon_cell_put(unsigned col, unsigned row, char ch, uint32_t fg_rgb, uint32_t bg_rgb)
{
	if (!fb.active || !cells_reserve(fb.cols, fb.rows) || !cells)
		return;
	if (col >= fb.cols || row >= fb.rows)
		return;
	uint32_t ofg = fb.fg, obg = fb.bg;
	fb.fg = pack(fg_rgb);
	fb.bg = pack(bg_rgb);
	unsigned id = pal_use();
	cells[(size_t)row * fb.cols + col] = (uint16_t)((id << 8) | (uint8_t)ch);
	draw_glyph_in(col, row, ch, fb.fg, fb.bg);
	fb.fg = ofg;
	fb.bg = obg;
}

unsigned fbcon_cols(void) { return fb.cols; }
