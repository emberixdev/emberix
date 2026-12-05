/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "surface.h"

/* The console's font, the same glyphs the boot log is drawn with. */
extern const uint8_t font8x16[95][16];

uint32_t gui_rgb(uint8_t r, uint8_t g, uint8_t b)
{
	return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* x / 255 for x <= 255 * 255, exactly, without a division: the shadow and the antialiased
 * corners blend every pixel of every window, and three integer divisions per channel there is
 * the single most expensive thing the frame does. */
static uint32_t div255(uint32_t x)
{
	return (x + 1 + (x >> 8)) >> 8;
}

uint32_t gui_mix(uint32_t a, uint32_t b, unsigned num, unsigned den)
{
	if (den == 0)
		return a;
	uint32_t ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
	uint32_t br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
	if (den == 255) {
		/* the common case: an 8-bit alpha, so the divisions become shifts */
		uint32_t r = div255(ar * (255 - num) + br * num);
		uint32_t g = div255(ag * (255 - num) + bg * num);
		uint32_t bl = div255(ab * (255 - num) + bb * num);
		return (r << 16) | (g << 8) | bl;
	}
	uint32_t r = (ar * (den - num) + br * num) / den;
	uint32_t g = (ag * (den - num) + bg * num) / den;
	uint32_t bl = (ab * (den - num) + bb * num) / den;
	return (r << 16) | (g << 8) | bl;
}

void surf_init(struct surface *s, uint32_t *px, int w, int h, int pitch)
{
	if (!s)
		return;
	s->px = px;
	s->w = w;
	s->h = h;
	s->pitch = pitch > 0 ? pitch : w;
	surf_clip_reset(s);
}

void surf_clip_reset(struct surface *s)
{
	if (!s)
		return;
	s->cx0 = 0;
	s->cy0 = 0;
	s->cx1 = s->w;
	s->cy1 = s->h;
}

void surf_clip_set(struct surface *s, int x, int y, int w, int h)
{
	if (!s)
		return;
	int x0 = x < 0 ? 0 : x;
	int y0 = y < 0 ? 0 : y;
	int x1 = x + w > s->w ? s->w : x + w;
	int y1 = y + h > s->h ? s->h : y + h;
	s->cx0 = x0;
	s->cy0 = y0;
	s->cx1 = x1 > x0 ? x1 : x0;
	s->cy1 = y1 > y0 ? y1 : y0;
}

void surf_clip_push_intersect(struct surface *s, int x, int y, int w, int h)
{
	if (!s)
		return;
	int x0 = x > s->cx0 ? x : s->cx0;
	int y0 = y > s->cy0 ? y : s->cy0;
	int x1 = x + w < s->cx1 ? x + w : s->cx1;
	int y1 = y + h < s->cy1 ? y + h : s->cy1;
	s->cx0 = x0;
	s->cy0 = y0;
	s->cx1 = x1 > x0 ? x1 : x0;
	s->cy1 = y1 > y0 ? y1 : y0;
}

void surf_clip_restore(struct surface *s, int cx0, int cy0, int cx1, int cy1)
{
	if (!s)
		return;
	s->cx0 = cx0;
	s->cy0 = cy0;
	s->cx1 = cx1;
	s->cy1 = cy1;
}

void gui_pixel(struct surface *s, int x, int y, uint32_t c)
{
	if (!s || !s->px)
		return;
	if (x < s->cx0 || x >= s->cx1 || y < s->cy0 || y >= s->cy1)
		return;
	s->px[(size_t)y * (size_t)s->pitch + (size_t)x] = c;
}

void gui_fill_rect(struct surface *s, int x, int y, int w, int h, uint32_t c)
{
	if (!s || !s->px || w <= 0 || h <= 0)
		return;
	int x0 = x < s->cx0 ? s->cx0 : x;
	int y0 = y < s->cy0 ? s->cy0 : y;
	int x1 = x + w > s->cx1 ? s->cx1 : x + w;
	int y1 = y + h > s->cy1 ? s->cy1 : y + h;
	if (x0 >= x1 || y0 >= y1)
		return;
	for (int row = y0; row < y1; row++) {
		uint32_t *p = s->px + (size_t)row * (size_t)s->pitch + (size_t)x0;
		for (int col = x0; col < x1; col++)
			*p++ = c;
	}
}

void gui_fill(struct surface *s, uint32_t c)
{
	if (!s)
		return;
	gui_fill_rect(s, s->cx0, s->cy0, s->cx1 - s->cx0, s->cy1 - s->cy0, c);
}

void gui_hline(struct surface *s, int x, int y, int w, uint32_t c)
{
	gui_fill_rect(s, x, y, w, 1, c);
}

void gui_vline(struct surface *s, int x, int y, int h, uint32_t c)
{
	gui_fill_rect(s, x, y, 1, h, c);
}

void gui_frame(struct surface *s, int x, int y, int w, int h, uint32_t c)
{
	if (w <= 0 || h <= 0)
		return;
	gui_hline(s, x, y, w, c);
	gui_hline(s, x, y + h - 1, w, c);
	gui_vline(s, x, y, h, c);
	gui_vline(s, x + w - 1, y, h, c);
}

void gui_line(struct surface *s, int x0, int y0, int x1, int y1, uint32_t c)
{
	if (y0 == y1) {
		int x = x0 < x1 ? x0 : x1;
		int w = (x0 < x1 ? x1 - x0 : x0 - x1) + 1;
		gui_hline(s, x, y0, w, c);
		return;
	}
	if (x0 == x1) {
		int y = y0 < y1 ? y0 : y1;
		int h = (y0 < y1 ? y1 - y0 : y0 - y1) + 1;
		gui_vline(s, x0, y, h, c);
		return;
	}
	/* Bresenham, for the small decorative lines the window frames use */
	int dx = x1 > x0 ? x1 - x0 : x0 - x1;
	int dy = y1 > y0 ? y0 - y1 : y1 - y0;
	int sx = x0 < x1 ? 1 : -1;
	int sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;
	for (;;) {
		gui_pixel(s, x0, y0, c);
		if (x0 == x1 && y0 == y1)
			break;
		int e2 = 2 * err;
		if (e2 >= dy) {
			err += dy;
			x0 += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y0 += sy;
		}
	}
}

void gui_blit_image(struct surface *s, const struct image *img, int x, int y, int maxw,
		    int maxh)
{
	if (!s || !img || !img->px || img->w <= 0 || img->h <= 0 || maxw <= 0 || maxh <= 0)
		return;
	int scale = 1;
	while (img->w / scale > maxw || img->h / scale > maxh)
		scale++;
	int dw = img->w / scale, dh = img->h / scale;
	if (dw <= 0 || dh <= 0)
		return;
	int ox = x + (maxw - dw) / 2;
	int oy = y + (maxh - dh) / 2;
	for (int dy = 0; dy < dh; dy++) {
		for (int dx = 0; dx < dw; dx++) {
			uint32_t p = img->px[(size_t)(dy * scale) * img->w + (size_t)(dx * scale)];
			uint32_t a = (p >> 24) & 0xFF;
			if (a == 0)
				continue;
			if (a != 0xFF) {
				/* blend against what is already there */
				int px = ox + dx, py = oy + dy;
				if (px < s->cx0 || px >= s->cx1 || py < s->cy0 || py >= s->cy1)
					continue;
				uint32_t under = s->px[(size_t)py * (size_t)s->pitch + (size_t)px];
				p = gui_mix(under, p | 0xFF000000u, a, 255);
			}
			gui_pixel(s, ox + dx, oy + dy, p);
		}
	}
}

/* Paint a colour over a rectangle at a given coverage (0 = leave the pixels, 255 = replace
 * them). gui_blend_rect()'s last argument is the weight of the pixels already there, the
 * opposite of what it reads like, and every overlay tuned against it by eye depends on that
 * behaviour; this is the form new code should use. */
void gui_paint_rect(struct surface *s, int x, int y, int w, int h, uint32_t c, unsigned cover)
{
	if (cover >= 255) {
		gui_fill_rect(s, x, y, w, h, c);
		return;
	}
	gui_blend_rect(s, x, y, w, h, c, 255u - cover);
}

void gui_blend_rect(struct surface *s, int x, int y, int w, int h, uint32_t c, unsigned a)
{
	if (!s || !s->px || w <= 0 || h <= 0 || a == 0)
		return;
	if (a >= 255) {
		gui_fill_rect(s, x, y, w, h, c);
		return;
	}
	int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
	if (x0 < s->cx0)
		x0 = s->cx0;
	if (y0 < s->cy0)
		y0 = s->cy0;
	if (x1 > s->cx1)
		x1 = s->cx1;
	if (y1 > s->cy1)
		y1 = s->cy1;
	for (int py = y0; py < y1; py++) {
		uint32_t *row = s->px + (size_t)py * (size_t)s->pitch;
		for (int px = x0; px < x1; px++)
			row[px] = gui_mix(c, row[px], a, 255);
	}
}

static int clamp_index(int i, int n)
{
	if (i < 0)
		return 0;
	if (i >= n)
		return n - 1;
	return i;
}

void gui_box_blur(struct surface *s, int x, int y, int w, int h, int radius, uint32_t *buf)
{
	if (!s || !s->px || !buf || w <= 0 || h <= 0 || radius <= 0)
		return;
	if (radius > 16)
		radius = 16;
	int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
	if (x0 < s->cx0)
		x0 = s->cx0;
	if (y0 < s->cy0)
		y0 = s->cy0;
	if (x1 > s->cx1)
		x1 = s->cx1;
	if (y1 > s->cy1)
		y1 = s->cy1;
	int bw = x1 - x0, bh = y1 - y0;
	if (bw < 2 || bh < 2)
		return;
	int r = radius;
	unsigned span = (unsigned)(2 * r + 1);

	/* horizontal: every row of the rectangle, a sliding window over the row */
	for (int py = y0; py < y1; py++) {
		uint32_t *row = s->px + (size_t)py * (size_t)s->pitch;
		for (int i = 0; i < bw; i++)
			buf[i] = row[x0 + i];
		unsigned sr = 0, sg = 0, sb = 0;
		for (int k = -r; k <= r; k++) {
			uint32_t p = buf[clamp_index(k, bw)];
			sr += (p >> 16) & 0xFFu;
			sg += (p >> 8) & 0xFFu;
			sb += p & 0xFFu;
		}
		for (int i = 0; i < bw; i++) {
			row[x0 + i] = ((sr / span) << 16) | ((sg / span) << 8) | (sb / span);
			uint32_t out = buf[clamp_index(i - r, bw)];
			uint32_t in = buf[clamp_index(i + r + 1, bw)];
			sr = sr - ((out >> 16) & 0xFFu) + ((in >> 16) & 0xFFu);
			sg = sg - ((out >> 8) & 0xFFu) + ((in >> 8) & 0xFFu);
			sb = sb - (out & 0xFFu) + (in & 0xFFu);
		}
	}

	/* vertical: every column, the same sliding window, with the column copied into the buffer */
	for (int px = x0; px < x1; px++) {
		for (int i = 0; i < bh; i++)
			buf[i] = s->px[(size_t)(y0 + i) * (size_t)s->pitch + (size_t)px];
		unsigned sr = 0, sg = 0, sb = 0;
		for (int k = -r; k <= r; k++) {
			uint32_t p = buf[clamp_index(k, bh)];
			sr += (p >> 16) & 0xFFu;
			sg += (p >> 8) & 0xFFu;
			sb += p & 0xFFu;
		}
		for (int i = 0; i < bh; i++) {
			s->px[(size_t)(y0 + i) * (size_t)s->pitch + (size_t)px] =
				((sr / span) << 16) | ((sg / span) << 8) | (sb / span);
			uint32_t out = buf[clamp_index(i - r, bh)];
			uint32_t in = buf[clamp_index(i + r + 1, bh)];
			sr = sr - ((out >> 16) & 0xFFu) + ((in >> 16) & 0xFFu);
			sg = sg - ((out >> 8) & 0xFFu) + ((in >> 8) & 0xFFu);
			sb = sb - (out & 0xFFu) + (in & 0xFFu);
		}
	}
}

static unsigned isqrt_u(unsigned v)
{
	unsigned r = 0, bit = 1u << 30;
	while (bit > v)
		bit >>= 2;
	while (bit) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return r;
}

unsigned gui_corner_cover(int rx, int ry, int r)
{
	if (r <= 0 || rx >= r || ry >= r)
		return 255;
	if (rx < 0 || ry < 0)
		return 0;
	int dx = 4 * r - 4 * rx - 2, dy = 4 * r - 4 * ry - 2;
	int dist4 = (int)isqrt_u((unsigned)(dx * dx + dy * dy));
	int cov = (4 * r - dist4 + 2) * 255 / 4;
	if (cov < 0)
		cov = 0;
	if (cov > 255)
		cov = 255;
	return (unsigned)cov;
}

static void put_blend(struct surface *s, int x, int y, uint32_t c, unsigned a)
{
	if (a == 0 || x < s->cx0 || x >= s->cx1 || y < s->cy0 || y >= s->cy1)
		return;
	uint32_t *p = &s->px[(size_t)y * (size_t)s->pitch + (size_t)x];
	*p = a >= 255 ? c : gui_mix(*p, c, a, 255);
}

void gui_round_rect(struct surface *s, int x, int y, int w, int h, int r, uint32_t top,
		    uint32_t bottom, unsigned alpha, unsigned corners)
{
	if (!s || w <= 0 || h <= 0 || alpha == 0)
		return;
	if (r * 2 > w)
		r = w / 2;
	if (r * 2 > h)
		r = h / 2;
	if (r < 0)
		r = 0;
	for (int row = 0; row < h; row++) {
		int py = y + row;
		if (py < s->cy0 || py >= s->cy1)
			continue;
		uint32_t c = h > 1 ? gui_mix(top, bottom, (unsigned)row, (unsigned)(h - 1)) : top;
		int x0 = x, x1 = x + w;
		int top_band = row < r, bot_band = row >= h - r;
		if (top_band || bot_band) {
			int ry = top_band ? row : h - 1 - row;
			bool left = corners & (top_band ? GUI_CORNER_TL : GUI_CORNER_BL);
			bool right = corners & (top_band ? GUI_CORNER_TR : GUI_CORNER_BR);
			for (int k = 0; k < r; k++) {
				if (left)
					put_blend(s, x + k, py, c,
						  gui_corner_cover(k, ry, r) * alpha / 255);
				if (right)
					put_blend(s, x + w - 1 - k, py, c,
						  gui_corner_cover(k, ry, r) * alpha / 255);
			}
			if (left)
				x0 += r;
			if (right)
				x1 -= r;
		}
		if (x0 < s->cx0)
			x0 = s->cx0;
		if (x1 > s->cx1)
			x1 = s->cx1;
		uint32_t *line = &s->px[(size_t)py * (size_t)s->pitch];
		if (alpha >= 255) {
			for (int px = x0; px < x1; px++)
				line[px] = c;
		} else {
			for (int px = x0; px < x1; px++)
				line[px] = gui_mix(line[px], c, alpha, 255);
		}
	}
}

/* One shadow pass, drawn only inside `clip`: the window body is painted over the shadow
 * afterwards, so blending the pixels behind the body was work whose result nobody sees. */
static void shadow_pass(struct surface *s, int sx, int sy, int sw, int sh, int rr, unsigned a,
			int cx, int cy, int cw, int ch)
{
	int k0 = s->cx0, k1 = s->cy0, k2 = s->cx1, k3 = s->cy1;
	surf_clip_push_intersect(s, cx, cy, cw, ch);
	gui_round_rect(s, sx, sy, sw, sh, rr, 0x000000u, 0x000000u, a, GUI_CORNER_ALL);
	surf_clip_restore(s, k0, k1, k2, k3);
}

void gui_shadow(struct surface *s, int x, int y, int w, int h, int r, int offset, unsigned alpha)
{
	if (!s || w <= 0 || h <= 0)
		return;
	/* three passes, biggest and faintest first: the edge falls off instead of stopping */
	for (int g = 3; g >= 1; g--) {
		int sx = x + offset - g, sy = y + offset - g;
		int sw = w + 2 * g, sh = h + 2 * g;
		int rr = r + g;
		unsigned a = alpha / (unsigned)(5 - g);
		int c = r > 0 ? r : 0;              /* the window's rounded corner box */
		int left = x - sx, top = y - sy;
		int right = sx + sw - (x + w), bottom = sy + sh - (y + h);
		if (top > 0)
			shadow_pass(s, sx, sy, sw, sh, rr, a, sx, sy, sw, top);
		if (bottom > 0)
			shadow_pass(s, sx, sy, sw, sh, rr, a, sx, y + h, sw, bottom);
		if (left > 0)
			shadow_pass(s, sx, sy, sw, sh, rr, a, sx, y, left, h);
		if (right > 0)
			shadow_pass(s, sx, sy, sw, sh, rr, a, x + w, y, right, h);
		/* the four corner boxes: the window's own rounding does not cover them */
		if (c > 0) {
			shadow_pass(s, sx, sy, sw, sh, rr, a, x, y, c, c);
			shadow_pass(s, sx, sy, sw, sh, rr, a, x + w - c, y, c, c);
			shadow_pass(s, sx, sy, sw, sh, rr, a, x, y + h - c, c, c);
			shadow_pass(s, sx, sy, sw, sh, rr, a, x + w - c, y + h - c, c, c);
		}
	}
}

/* The whole shadow, unoptimised: for a caller that does not paint over its own rect (the
 * taskbar's two-row shadow above the bar, whose "body" is the bar below it). */
void gui_shadow_full(struct surface *s, int x, int y, int w, int h, int r, int offset,
		     unsigned alpha)
{
	if (!s || w <= 0 || h <= 0)
		return;
	for (int g = 3; g >= 1; g--)
		gui_round_rect(s, x + offset - g, y + offset - g, w + 2 * g, h + 2 * g, r + g,
			       0x000000u, 0x000000u, alpha / (unsigned)(5 - g), GUI_CORNER_ALL);
}

void gui_blit_stretch(struct surface *s, const struct image *img, int x, int y, int w, int h)
{
	if (!s || !img || !img->px || img->w <= 0 || img->h <= 0 || w <= 0 || h <= 0)
		return;
	/* The source position is stepped, not divided: sx = dx * img->w / w exactly, kept by an
	 * accumulator, so the wallpaper costs one add and one compare per pixel instead of two
	 * integer divisions (the divisions were the most expensive thing on the screen). */
	int x0 = x < s->cx0 ? s->cx0 : x;
	int x1 = x + w > s->cx1 ? s->cx1 : x + w;
	if (x0 >= x1)
		return;
	for (int dy = 0; dy < h; dy++) {
		int py = y + dy;
		if (py < s->cy0 || py >= s->cy1)
			continue;
		int sy = (int)((long)dy * img->h / h);
		if (sy >= img->h)
			sy = img->h - 1;
		const uint32_t *row = img->px + (size_t)sy * (size_t)img->w;
		uint32_t *dst = s->px + (size_t)py * (size_t)s->pitch;
		long acc = (long)(x0 - x) * img->w;
		int sx = (int)(acc / w);
		acc -= (long)sx * w;
		if (sx >= img->w)
			sx = img->w - 1;
		for (int px = x0; px < x1; px++) {
			uint32_t p = row[sx];
			uint32_t a = (p >> 24) & 0xFF;
			if (a == 0) {
				/* transparent: leave what is underneath */
			} else if (a == 0xFF) {
				dst[px] = p;
			} else {
				dst[px] = gui_mix(dst[px], p | 0xFF000000u, a, 255);
			}
			acc += img->w;
			while (acc >= w && sx + 1 < img->w) {
				acc -= w;
				sx++;
			}
		}
	}
}

void gui_blit_region(struct surface *s, const struct image *img, int sx, int sy, int sw, int sh,
		     int dx, int dy, int dw, int dh)
{
	if (!s || !img || !img->px || img->w <= 0 || img->h <= 0 || sw <= 0 || sh <= 0 || dw <= 0 ||
	    dh <= 0)
		return;
	/* the source rectangle is clamped to the picture: a window at the edge of the screen asks
	 * for a pixel that is not there */
	if (sx < 0)
		sx = 0;
	if (sy < 0)
		sy = 0;
	if (sx + sw > img->w)
		sw = img->w - sx;
	if (sy + sh > img->h)
		sh = img->h - sy;
	if (sw <= 0 || sh <= 0)
		return;
	int x0 = dx < s->cx0 ? s->cx0 : dx;
	int x1 = dx + dw > s->cx1 ? s->cx1 : dx + dw;
	if (x0 >= x1)
		return;
	for (int py = dy; py < dy + dh; py++) {
		if (py < s->cy0 || py >= s->cy1)
			continue;
		int ry = (int)((long)(py - dy) * sh / dh);
		if (ry >= sh)
			ry = sh - 1;
		const uint32_t *row = img->px + (size_t)(sy + ry) * (size_t)img->w + sx;
		uint32_t *dst = s->px + (size_t)py * (size_t)s->pitch;
		for (int px = x0; px < x1; px++) {
			int rx = (int)((long)(px - dx) * sw / dw);
			if (rx >= sw)
				rx = sw - 1;
			uint32_t p = row[rx];
			uint32_t a = (p >> 24) & 0xFF;
			if (a == 0)
				continue;
			if (a == 0xFF)
				dst[px] = p;
			else
				dst[px] = gui_mix(dst[px], p | 0xFF000000u, a, 255);
		}
	}
}

void gui_downsample(struct surface *dst, const struct surface *src, int x, int y, int w, int h)
{
	if (!dst || !src || !dst->px || !src->px || dst->w <= 0 || dst->h <= 0 || w <= 0 || h <= 0)
		return;
	for (int j = 0; j < dst->h; j++) {
		int sy = y + (int)((long)j * h / dst->h);
		if (sy < 0)
			sy = 0;
		if (sy >= src->h)
			sy = src->h - 1;
		uint32_t *row = dst->px + (size_t)j * (size_t)dst->pitch;
		const uint32_t *srow = src->px + (size_t)sy * (size_t)src->pitch;
		for (int i = 0; i < dst->w; i++) {
			int sx = x + (int)((long)i * w / dst->w);
			if (sx < 0)
				sx = 0;
			if (sx >= src->w)
				sx = src->w - 1;
			row[i] = srow[sx];
		}
	}
}

void gui_upsample_bilinear(struct surface *s, const struct surface *src, int dx, int dy, int dw,
			   int dh)
{
	if (!s || !src || !s->px || !src->px || dw <= 0 || dh <= 0 || src->w <= 0 || src->h <= 0)
		return;
	/* 16.16 fixed point, so the taps are four multiplies and no division per pixel */
	long stepx = dw > 1 ? ((long)(src->w - 1) << 16) / (dw - 1) : 0;
	long stepy = dh > 1 ? ((long)(src->h - 1) << 16) / (dh - 1) : 0;
	long fy = 0;
	for (int j = 0; j < dh; j++) {
		int y0 = (int)(fy >> 16);
		int y1 = y0 + 1 < src->h ? y0 + 1 : y0;
		unsigned wy = (unsigned)((fy >> 8) & 0xFF);
		int py = dy + j;
		if (py >= s->cy0 && py < s->cy1) {
			const uint32_t *r0 = src->px + (size_t)y0 * (size_t)src->pitch;
			const uint32_t *r1 = src->px + (size_t)y1 * (size_t)src->pitch;
			long fx = 0;
			for (int i = 0; i < dw; i++) {
				int x0 = (int)(fx >> 16);
				int x1 = x0 + 1 < src->w ? x0 + 1 : x0;
				unsigned wx = (unsigned)((fx >> 8) & 0xFF);
				uint32_t a = r0[x0], b = r0[x1], c = r1[x0], d = r1[x1];
				uint32_t top = gui_mix(a, b, wx, 256);
				uint32_t bot = gui_mix(c, d, wx, 256);
				uint32_t px = gui_mix(top, bot, wy, 256);
				int px_x = dx + i;
				if (px_x >= s->cx0 && px_x < s->cx1)
					s->px[(size_t)py * (size_t)s->pitch + px_x] = px;
				fx += stepx;
			}
		}
		fy += stepy;
	}
}

int gui_text_width(const char *t, size_t len)
{
	(void)t;
	return (int)len * GUI_FONT_W;
}

int gui_text_height(void)
{
	return GUI_FONT_H;
}

int gui_text_fit(int width)
{
	if (width <= 0)
		return 0;
	return width / GUI_FONT_W;
}

int gui_text(struct surface *s, int x, int y, const char *t, size_t len, uint32_t fg,
	     uint32_t bg)
{
	if (!s || !t)
		return 0;
	int drawn = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned ch = (unsigned char)t[i];
		unsigned glyph = (ch >= 0x20 && ch < 0x7F) ? ch - 0x20 : (unsigned)'?' - 0x20;
		const uint8_t *rows = font8x16[glyph];
		int gx = x + (int)i * GUI_FONT_W;
		for (int r = 0; r < GUI_FONT_H; r++) {
			uint8_t bits = rows[r];
			for (int b = 0; b < 8; b++) {
				bool on = (bits & (0x80u >> b)) != 0;
				if (!on && bg == GUI_TRANSPARENT)
					continue;
				gui_pixel(s, gx + b, y + r, on ? fg : bg);
			}
		}
		drawn++;
	}
	return drawn;
}
