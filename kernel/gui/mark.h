/* SPDX-License-Identifier: Apache-2.0 */
#ifndef EMBERIX_GUI_MARK_H
#define EMBERIX_GUI_MARK_H

#include <stdint.h>

struct surface;

/* The Emberix mark: a checkered flag with the word EMBER on it. The colours are handed in, so the
 * same drawing serves the two colourways: a dark cloth and a bright one, each with the word set on
 * a light band so the checker never fights the letters. */
struct mark_ink {
	uint32_t dark;   /* the dark squares of the checker */
	uint32_t light;  /* the light squares */
	uint32_t band;   /* the solid band the word is knocked out of */
	uint32_t pole;   /* the flag's pole */
	uint32_t letter; /* the word on the band */
};

extern const struct mark_ink mark_ink_dark;
extern const struct mark_ink mark_ink_bright;

/* Draw the mark inside the square at x, y of side `size`. Nothing is drawn outside it. */
/* The size below which the wave is not worth its pixels: the taskbar orb, the 16, 32 and 48 px
 * assets and every small icon stay flat and legible. */
#define MARK_WAVE_MIN 64

void mark_draw(struct surface *s, int x, int y, int size, const struct mark_ink *ink);
/* The same mark with the cloth mid-flutter; identical to mark_draw below MARK_WAVE_MIN. */
void mark_draw_wave(struct surface *s, int x, int y, int size, const struct mark_ink *ink);
/* The Hearth mark: the four-point spark the user chose, white, from its 16 x 16 alpha mask. The
 * mask is scaled nearest-neighbour, never resampled, so 16 px is the mask exactly and a larger
 * size keeps hard edges. */
void mark_draw_spark(struct surface *s, int x, int y, int size);
/* The same spark as a vector: two crossed tapered diamonds, so a large size is clean instead of
 * a 16 px mask upsampled. For the header's picture slot, not for the small sizes. */
void mark_draw_star(struct surface *s, int x, int y, int size, uint32_t colour);

/* The mark on a rounded plate of one colour, for a background the mark cannot rely on. */
void mark_draw_badge_wave(struct surface *s, int x, int y, int size, const struct mark_ink *ink,
			  uint32_t plate);
void mark_draw_badge(struct surface *s, int x, int y, int size, const struct mark_ink *ink,
		     uint32_t plate);

/* The version label in the bitmap face: fixed width, all caps, every edge on a whole pixel, the
 * way an old game's frame counter looked. `scale` multiplies each font pixel into a block, so the
 * glyphs stay sharp at any size. Returns the width drawn. */
int mark_label_width(int scale, const char *text);

/* The wordmark beside the flag. The order is fixed: EMBER where there is room, then EMBR, then
 * EMR - and it never drops to a smaller scale to fit a longer word. Returns the form to draw. */
const char *mark_word_pick(int scale, int max_width);
/* Draws the longest form that fits and returns it. */
const char *mark_word(struct surface *s, int x, int y, int scale, int max_width, uint32_t ink,
		      uint32_t shadow);
int mark_label(struct surface *s, int x, int y, int scale, const char *text, uint32_t ink,
	       uint32_t shadow);

#endif
