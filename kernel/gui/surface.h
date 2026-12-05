/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A surface: a rectangle of 32-bit pixels the GUI draws into.
 *
 * The framebuffer is one surface; a window's contents are drawn into it through a clip
 * rectangle, so a window can never paint outside its own area even if the caller asks it to.
 * Everything here is a pure function of the pixels: no allocation, no state outside the
 * surface, and the whole file runs on the host in the test suite, which is how the drawing
 * and the clipping get checked without a screen.
 */
#ifndef GUI_SURFACE_H
#define GUI_SURFACE_H

#include <emberix/types.h>
#include "../image/image.h"

#define GUI_TRANSPARENT 0xFFFFFFFFu   /* as a background: leave the pixel alone */
#define GUI_FONT_W 8
#define GUI_FONT_H 16

struct surface {
	uint32_t *px;
	int w, h;
	int pitch;            /* pixels per row, at least w */
	int cx0, cy0, cx1, cy1;   /* clip rectangle, half open: x in [cx0,cx1) */
};

uint32_t gui_rgb(uint8_t r, uint8_t g, uint8_t b);
uint32_t gui_mix(uint32_t a, uint32_t b, unsigned num, unsigned den);

void surf_init(struct surface *s, uint32_t *px, int w, int h, int pitch);
void surf_clip_set(struct surface *s, int x, int y, int w, int h);
void surf_clip_reset(struct surface *s);
void surf_clip_push_intersect(struct surface *s, int x, int y, int w, int h);
void surf_clip_restore(struct surface *s, int cx0, int cy0, int cx1, int cy1);

void gui_pixel(struct surface *s, int x, int y, uint32_t c);
void gui_fill(struct surface *s, uint32_t c);
void gui_fill_rect(struct surface *s, int x, int y, int w, int h, uint32_t c);
void gui_frame(struct surface *s, int x, int y, int w, int h, uint32_t c);
void gui_hline(struct surface *s, int x, int y, int w, uint32_t c);
void gui_vline(struct surface *s, int x, int y, int h, uint32_t c);
/* A one-pixel line from (x0,y0) to (x1,y1), either axis-aligned or diagonal. */
void gui_line(struct surface *s, int x0, int y0, int x1, int y1, uint32_t c);

/* An image, scaled down by a whole number when it does not fit, centred in the box. */
void gui_blit_image(struct surface *s, const struct image *img, int x, int y, int maxw,
		    int maxh);
/* An image scaled to exactly fill a rectangle, nearest neighbour: the desktop wallpaper. */
void gui_blit_stretch(struct surface *s, const struct image *img, int x, int y, int w, int h);
/* One rectangle of an image, scaled to fill a destination rectangle, nearest neighbour. The
 * glass frame takes the wallpaper under a window out of a cached blurred copy with this, so a
 * frame costs one scaled blit and never a blur. */
void gui_blit_region(struct surface *s, const struct image *img, int sx, int sy, int sw, int sh,
		     int dx, int dy, int dw, int dh);

/* Rounded rectangles with antialiased corners, a vertical gradient from `top` to `bottom`, and
 * an overall opacity (255 = solid). `corners` says which corners are rounded. */
#define GUI_CORNER_TL 1
#define GUI_CORNER_TR 2
#define GUI_CORNER_BL 4
#define GUI_CORNER_BR 8
#define GUI_CORNER_ALL 15
#define GUI_CORNER_TOP (GUI_CORNER_TL | GUI_CORNER_TR)
void gui_round_rect(struct surface *s, int x, int y, int w, int h, int r, uint32_t top,
		    uint32_t bottom, unsigned alpha, unsigned corners);
/* The coverage (0..255) of the pixel at (rx, ry) inside an r x r corner block whose outer
 * corner is (0,0): the rounded edge is 1 px wide and smooth. */
unsigned gui_corner_cover(int rx, int ry, int r);
/* A soft shadow under a rounded rectangle: three passes of growing size and falling opacity. */
/* A soft shadow behind a rect. It assumes the rect is painted over afterwards, so it only
 * blends the ring that stays visible; gui_shadow_full blends the whole thing. */
void gui_shadow(struct surface *s, int x, int y, int w, int h, int r, int offset, unsigned alpha);
/*
 * A translucent fill: `c` at `a` of 255 over what is already there, clipped like every other
 * drawing call. This is what a glass window body is made of.
 */
void gui_blend_rect(struct surface *s, int x, int y, int w, int h, uint32_t c, unsigned a);
/* the same rectangle, taking a coverage instead of a retained-backdrop weight */
void gui_paint_rect(struct surface *s, int x, int y, int w, int h, uint32_t c, unsigned cover);
/*
 * A box blur of one rectangle of the surface, in place: horizontal pass, then vertical, each a
 * sliding sum so the cost is one add and one subtract per pixel per pass whatever the radius.
 * `radius` is clamped to 1..16. `buf` is the caller's scratch, at least max(w,h) pixels, so this
 * allocates nothing. Used for the Aero glass: the wallpaper behind a window is blurred once and
 * cached, not every frame.
 */
void gui_box_blur(struct surface *s, int x, int y, int w, int h, int radius, uint32_t *buf);
void gui_shadow_full(struct surface *s, int x, int y, int w, int h, int r, int offset,
		     unsigned alpha);

/*
 * The two halves of a real backdrop blur: bring a rectangle of the framebuffer down to a size a
 * blur can afford, and stretch the blurred result back over the glass smoothly. Together they
 * are what makes Aero glass show the shape of what is behind it without letting it be read.
 */
void gui_downsample(struct surface *dst, const struct surface *src, int x, int y, int w, int h);
void gui_upsample_bilinear(struct surface *s, const struct surface *src, int dx, int dy, int dw,
			   int dh);

/* Text: the 8x16 font the console already uses. bg may be GUI_TRANSPARENT. */
int gui_text(struct surface *s, int x, int y, const char *t, size_t len, uint32_t fg,
	     uint32_t bg);
int gui_text_width(const char *t, size_t len);
int gui_text_height(void);
/* The number of characters that fit in `width` pixels. */
int gui_text_fit(int width);

/* The console's font, shared so a window and the boot log use the same glyphs. */
extern const uint8_t font8x16[95][16];

#endif
