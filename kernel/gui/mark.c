/* SPDX-License-Identifier: Apache-2.0 */
/* The Emberix mark, drawn from the size it is given: one piece of code for the 16 px taskbar icon,
 * the start orb, the desktop watermark, the about panel and the PNG assets in media/mark. There is
 * no image to keep in step, and nothing is antialiased - at these sizes a soft edge is what turns
 * a flag into a grey smudge, so every edge lands on a whole pixel. */

#include "gui/mark.h"
#include "gui/surface.h"
#include "gui/hearth_mark.h"

/* A dark cloth with a light band, for light backgrounds and the blue start orb. */
const struct mark_ink mark_ink_dark = { 0x0B1B2Bu, 0xFFFFFFu, 0xDCE6F1u, 0xFFFFFFu, 0x0B1B2Bu };
/* The same mark flipped: a bright cloth with the same light band and a darker word on it. */
const struct mark_ink mark_ink_bright = { 0x2E5C8Au, 0xFFFFFFu, 0xDCE6F1u, 0xFFFFFFu, 0x14202Eu };

/* The Hearth mark, as the user chose it: a four-point spark. The mask is the artwork; drawing it
 * is a nearest-neighbour scale of that mask, so the 16 px case is exact and a larger one has even,
 * hard edges rather than the soft ones a resampled picture would give. */
void mark_draw_spark(struct surface *s, int x, int y, int size)
{
	if (!s || size <= 0)
		return;
	for (int py = 0; py < size; py++) {
		int sy = py * 16 / size;
		for (int px = 0; px < size; px++) {
			int sx = px * 16 / size;
			unsigned a = hearth_mark16_alpha[sy][sx];
			if (a)
				gui_blend_rect(s, x + px, y + py, 1, 1, 0xFFFFFFu, a);
		}
	}
}

/* The flutter. The cloth is displaced by one travelling wave across its width, pinned at the pole
 * and growing toward the free end, and every column moves by a whole number of pixels, so the band
 * and the word ride the fabric and every edge stays hard. The pole never moves. */
static int wave_amp;             /* 0 = the flat mark */
static int wave_x0, wave_w;      /* the cloth's columns, in surface coordinates */

static const int sin1000[32] = { 0,    195,  383,  556,  707,  831,  924,  981,
				 1000, 981,  924,  831,  707,  556,  383,  195,
				 0,    -195, -383, -556, -707, -831, -924, -981,
				 -1000, -981, -924, -831, -707, -556, -383, -195 };

static int cloth_dy(int c, int w, int amp)
{
	if (c < 0)
		c = 0;
	if (w < 1)
		w = 1;
	int phase = (c * 32 * 9) / (w * 10);            /* nine tenths of a wave across the cloth */
	int grow = 30 + 70 * c / w;                     /* 30% at the pole, 100% at the free end */
	return amp * grow * sin1000[phase % 32] / 100000;
}

/* Every cloth fill goes through here, so the checker, the band and the word are displaced by the
 * same wave and cannot drift apart. */
static void cloth_fill(struct surface *s, int x, int y, int w, int h, uint32_t c)
{
	if (wave_amp <= 0 || w < 1) {
		gui_fill_rect(s, x, y, w, h, c);
		return;
	}
	for (int cx = x; cx < x + w; cx++)
		gui_fill_rect(s, cx, y + cloth_dy(cx - wave_x0, wave_w, wave_amp), 1, h, c);
}

/* The word on the cloth. A word over a checker fights the checker, so the letters never sit on
 * it: a solid band runs the full width of the cloth and the word is knocked out of the band. The
 * checker stays above and below, which is what makes it a flag. */

/* A 3 x 5 face for the sizes where the 8 x 16 face cannot fit inside the band. Five rows is the
 * least that still holds an E, an M, a B and an R apart. */
struct micro_glyph {
	char c;
	const char *rows[5];
};
static const struct micro_glyph micro_face[4] = {
	{ 'E', { "###", "#..", "###", "#..", "###" } },
	{ 'M', { "#.#", "###", "###", "#.#", "#.#" } },
	{ 'B', { "##.", "#.#", "##.", "#.#", "##." } },
	{ 'R', { "##.", "#.#", "##.", "#.#", "#.#" } },
};

static int micro_width(int scale, const char *text)
{
	int n = 0;
	while (text[n])
		n++;
	return n > 0 ? (n * 3 + (n - 1)) * scale : 0;
}

static const char *const cloth_forms[3] = { "EMBER", "EMBR", "EMR" };

static void micro_text(struct surface *s, int x, int y, int scale, const char *text, uint32_t c)
{
	int i = 0;
	for (const char *p = text; *p; p++, i++) {
		const struct micro_glyph *g = NULL;
		for (unsigned k = 0; k < sizeof micro_face / sizeof micro_face[0]; k++)
			if (micro_face[k].c == *p)
				g = &micro_face[k];
		if (!g)
			continue;
		for (int r = 0; r < 5; r++)
			for (int b = 0; b < 3; b++)
				if (g->rows[r][b] == '#')
					cloth_fill(s, x + (i * 4 + b) * scale, y + r * scale,
						   scale, scale, c);
	}
}

/* The word, in the 8 x 16 face, with one font pixel of tracking between letters: without it the M
 * crowds the E and the word reads as a block. */
static int word_width(int scale, int track, const char *text)
{
	int n = 0;
	while (text[n])
		n++;
	return n > 0 ? (n * 8 + (n - 1) * track) * scale : 0;
}

static void word_text(struct surface *s, int x, int y, int scale, int track, const char *text,
		      uint32_t c)
{
	int i = 0;
	for (const char *p = text; *p; p++, i++) {
		unsigned ch = (unsigned char)*p;
		unsigned g = (ch >= 0x20 && ch < 0x7F) ? ch - 0x20 : (unsigned)'?' - 0x20;
		for (int r = 0; r < 16; r++) {
			uint8_t bits = font8x16[g][r];
			for (int b = 0; b < 8; b++)
				if (bits & (0x80u >> b))
					cloth_fill(s, x + (i * (8 + track) + b) * scale, y + r * scale,
						   scale, scale, c);
		}
	}
}

/* The band: a solid light bar across the cloth with the word knocked out of it. The caller gives
 * it a whole number of checker rows, so the checker above and below it always lands on the grid;
 * inside, the word is centred with the padding left over. Returns the height it used, or 0 when
 * no form fits. */
static int cloth_word(struct surface *s, int x, int y, int w, int h, const struct mark_ink *ink)
{
	int pad = h / 16;
	if (pad < 1)
		pad = 1;
	if (w < 24)
		pad = 0;
	int room = w - 2 * pad;
	int fit = h - 2 * pad;
	/* The longest form wins unless setting it would shrink it badly: a form is only skipped when
	 * the height it can reach is less than two thirds of what the best form reaches. The two faces
	 * are only comparable in pixels, so the heights are compared, not the scales. So EMBER keeps
	 * the cloth at 512, and EMBR is chosen over a five pixel EMR at 48. */
	int fs[3] = { 0, 0, 0 };      /* the largest scale each form reaches */
	int fface[3] = { 0, 0, 0 };   /* 0 = the 8 x 16 face, 1 = the 3 x 5 face */
	int ftr[3] = { 0, 0, 0 };
	int fw[3] = { 0, 0, 0 };
	int fbh[3] = { 0, 0, 0 };
	int fh[3] = { 0, 0, 0 };
	int best = 0;
	for (unsigned i = 0; i < 3; i++) {
		for (int scale = fit / 16; scale >= 1; scale--) {
			int ok = 0;
			for (int track = 1; track >= 0; track--) {
				int tw = word_width(scale, track, cloth_forms[i]);
				if (tw > room)
					continue;
				fs[i] = scale;
				fface[i] = 0;
				ftr[i] = track;
				fw[i] = tw;
				fbh[i] = 16 * scale;
				fh[i] = 16 * scale;
				ok = 1;
				break;
			}
			if (ok)
				break;
		}
		if (fs[i] == 0) {
			for (int scale = fit / 5; scale >= 1; scale--) {
				int tw = micro_width(scale, cloth_forms[i]);
				if (tw > room)
					continue;
				fs[i] = scale;
				fface[i] = 1;
				fw[i] = tw;
				fbh[i] = 5 * scale;
				fh[i] = 5 * scale;
				break;
			}
		}
		if (fh[i] > best)
			best = fh[i];
	}
	if (best == 0)
		return 0;
	for (unsigned i = 0; i < 3; i++) {
		if (fs[i] == 0 || fh[i] * 3 < best * 2)
			continue;
		cloth_fill(s, x, y, w, h, ink->band);
		int ty = y + (h - fbh[i]) / 2;
		int tx = x + (w - fw[i]) / 2;
		if (fface[i] == 0)
			word_text(s, tx, ty, fs[i], ftr[i], cloth_forms[i], ink->letter);
		else
			micro_text(s, tx, ty, fs[i], cloth_forms[i], ink->letter);
		return h;
	}
	return 0;
}

static void mark_draw_impl(struct surface *s, int x, int y, int size, const struct mark_ink *ink,
			   int amp)
{
	if (!s || !ink)
		return;
	if (size < 10)
		size = 10;
	/* A real grid, not a token row of squares: six columns and five rows where there is room,
	 * four and four where there is not. The checker is the identity, so it gets the cloth; the
	 * word sits on a band cut out of the middle of it. */
	int cols = size < 64 ? 4 : 6;
	int rows = size < 64 ? 4 : 5;
	int pole = size / 12;
	if (pole < 2)
		pole = 2;
	int sq = (size - pole) / cols;
	if (sq < 2)
		sq = 2;
	int cloth_w = sq * cols, cloth_h = sq * rows;
	if (cloth_w + pole > size)
		cloth_w = size - pole;
	if (cloth_h > size)
		cloth_h = size;
	int top = y + (size - cloth_h) / 2 - size / 16;   /* the cloth rides high, as a flag does */
	if (top < y)
		top = y;
	if (top + cloth_h > y + size)
		top = y + size - cloth_h;
	/* the wave is set before anything is drawn, so the checker, the band and the word all read the
	 * same displacement */
	wave_amp = amp;
	wave_x0 = x + pole;
	wave_w = cloth_w;
	/* the pole shows above and below the cloth, so it reads as a pole and not as an edge */
	int py = top - size / 8;
	int ph = cloth_h + size / 8 + size / 6;
	if (py < y) {
		ph -= y - py;
		py = y;
	}
	if (py + ph > y + size)
		ph = y + size - py;
	gui_fill_rect(s, x, py, pole, ph, ink->pole);
	/* the checker starts dark at the top left, so it never merges into the light pole */
	for (int r = 0; r < rows; r++)
		for (int c = 0; c < cols; c++) {
			int cx = x + pole + c * sq;
			int cw = sq;
			if (cx + cw > x + size)
				cw = x + size - cx;
			if (cw <= 0 || top + r * sq >= y + size)
				continue;
			int ch = sq;
			if (top + r * sq + ch > y + size)
				ch = y + size - (top + r * sq);
			cloth_fill(s, cx, top + r * sq, cw, ch,
				   ((r + c) & 1) ? ink->light : ink->dark);
		}
	/* Two full rows of checker above the band and one below it: the checker is the identity, so
	 * the band gets only the rows it needs and the word is sized to them. At 16 px there is no
	 * room for that, and the cloth itself becomes the band. */
	int above = rows >= 5 ? 2 : 1;
	int below = 1;
	int band_rows = rows - above - below;
	if (band_rows < 1)
		band_rows = 1;
	int band_room = band_rows * sq;
	int whole = 0;
	if (band_room < 8) {
		whole = 1;
		band_room = cloth_h;
	}
	int band_h = cloth_word(s, x + pole, whole ? top : top + above * sq, cloth_w, band_room, ink);
	if (band_h <= 0 && !whole) {
		/* No word fits between the checker rows. The word is the mark, so it gets the whole
		 * cloth: the band becomes the cloth and the checker gives way at this size. */
		cloth_fill(s, x + pole, top, cloth_w, cloth_h, ink->band);
		band_h = cloth_word(s, x + pole, top, cloth_w, cloth_h, ink);
	}
	if (band_h <= 0) {
		/* no word fits: a plain band, so the mark is still the flag */
		int bh = cloth_h / 3;
		if (bh < 3)
			bh = 3;
		cloth_fill(s, x + pole, top + (cloth_h - bh) / 2, cloth_w, bh, ink->band);
	}
	wave_amp = 0;
}

void mark_draw(struct surface *s, int x, int y, int size, const struct mark_ink *ink)
{
	mark_draw_impl(s, x, y, size, ink, 0);
}

/* The mark with the cloth mid-flutter. Below MARK_WAVE_MIN the wave costs more than it gives - at
 * 48 px and under the displacement is a pixel or two and the word pays for it - so those sizes
 * stay flat. */
void mark_draw_wave(struct surface *s, int x, int y, int size, const struct mark_ink *ink)
{
	int amp = size / 24;
	if (size < MARK_WAVE_MIN || amp < 2)
		amp = 0;
	mark_draw_impl(s, x, y, size, ink, amp);
}

static void mark_badge_impl(struct surface *s, int x, int y, int size, const struct mark_ink *ink,
			    uint32_t plate, int wave)
{
	if (!s || !ink || size < 12)
		return;
	int r = size / 8;
	gui_round_rect(s, x, y, size, size, r, plate, plate, 255, GUI_CORNER_ALL);
	int m = size - size / 12;
	if (wave)
		mark_draw_wave(s, x + (size - m) / 2, y + (size - m) / 2, m, ink);
	else
		mark_draw(s, x + (size - m) / 2, y + (size - m) / 2, m, ink);
}

void mark_draw_badge(struct surface *s, int x, int y, int size, const struct mark_ink *ink,
		     uint32_t plate)
{
	mark_badge_impl(s, x, y, size, ink, plate, 0);
}

void mark_draw_badge_wave(struct surface *s, int x, int y, int size, const struct mark_ink *ink,
			  uint32_t plate)
{
	mark_badge_impl(s, x, y, size, ink, plate, 1);
}

int mark_label_width(int scale, const char *text)
{
	if (!text || scale < 1)
		return 0;
	int n = 0;
	while (text[n])
		n++;
	return n * 8 * scale;
}

/* One pass of the bitmap face: each set pixel of font8x16 becomes a scale x scale block, so the
 * glyph edges stay hard at every size. */
static void label_pass(struct surface *s, int x, int y, int scale, const char *text, uint32_t c)
{
	int i = 0;
	for (const char *p = text; *p; p++, i++) {
		unsigned ch = (unsigned char)*p;
		unsigned g = (ch >= 0x20 && ch < 0x7F) ? ch - 0x20 : (unsigned)'?' - 0x20;
		for (int r = 0; r < 16; r++) {
			uint8_t bits = font8x16[g][r];
			for (int b = 0; b < 8; b++)
				if (bits & (0x80u >> b))
					gui_fill_rect(s, x + (i * 8 + b) * scale, y + r * scale,
						      scale, scale, c);
		}
	}
}

int mark_label(struct surface *s, int x, int y, int scale, const char *text, uint32_t ink,
	       uint32_t shadow)
{
	if (!s || !text)
		return 0;
	if (scale < 1)
		scale = 1;
	/* the shadow goes down first and in one pass, so no shadow block lands on a neighbour's ink */
	if (shadow)
		label_pass(s, x + scale, y + scale, scale, text, shadow);
	label_pass(s, x, y, scale, text, ink);
	return mark_label_width(scale, text);
}

const char *mark_word_pick(int scale, int max_width)
{
	/* longest first, and the fallbacks are the fixed order: EMBER, EMBR, EMR */
	static const char *const forms[3] = { "EMBER", "EMBR", "EMR" };
	for (int i = 0; i < 3; i++)
		if (mark_label_width(scale, forms[i]) <= max_width)
			return forms[i];
	/* even EMR does not fit: it is still the form, and the caller has to make room rather than
	 * squeeze the type */
	return forms[2];
}

const char *mark_word(struct surface *s, int x, int y, int scale, int max_width, uint32_t ink,
		      uint32_t shadow)
{
	const char *form = mark_word_pick(scale, max_width);
	mark_label(s, x, y, scale, form, ink, shadow);
	return form;
}
/* The spark as a shape rather than a mask: two rhombi crossed at the middle, sampled 4x4 per
 * pixel so the points stay sharp at any size. The mask is the drawing the user chose and it
 * stays exact at the sizes it was drawn for; this is only for the size where a 16 px mask would
 * have to be tripled to exist. */
void mark_draw_star(struct surface *s, int x, int y, int size, uint32_t colour)
{
	if (!s || size <= 0)
		return;
	const int half = size / 2;
	const int thin = size / 9 > 0 ? size / 9 : 1;
	for (int py = 0; py < size; py++) {
		for (int px = 0; px < size; px++) {
			unsigned hits = 0;
			for (int sy = 0; sy < 4; sy++) {
				for (int sx = 0; sx < 4; sx++) {
					/* sample at the centre of the sub-cell, in half-size units */
					int dx = (px * 4 + sx) * 2 - size * 4 + 4;
					int dy = (py * 4 + sy) * 2 - size * 4 + 4;
					int ax = dx < 0 ? -dx : dx;
					int ay = dy < 0 ? -dy : dy;
					bool tall = ax / (thin * 4 / 2 + 1) + ay / (half * 4) <= 1;
					bool wide = ay / (thin * 4 / 2 + 1) + ax / (half * 4) <= 1;
					if (tall || wide)
						hits++;
				}
			}
			if (hits)
				gui_blend_rect(s, x + px, y + py, 1, 1, colour,
					       (unsigned)(hits * 255 / 16));
		}
	}
}
