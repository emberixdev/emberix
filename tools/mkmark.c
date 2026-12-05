/* SPDX-License-Identifier: Apache-2.0 */
/* Render the Emberix mark into square PPM images at the sizes the tree ships: the small icons, the
 * large artwork, and the 512 px square that is the GitHub avatar. The drawing is the same code the
 * system runs (kernel/gui/mark.c), so an asset can never drift from what the OS shows. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gui/mark.h"
#include <emberix/version.h>
#include "gui/surface.h"

static int write_ppm(const char *path, const struct surface *s)
{
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "mkmark: cannot write %s\n", path);
		return 1;
	}
	fprintf(f, "P6\n%d %d\n255\n", s->w, s->h);
	for (size_t i = 0; i < (size_t)s->w * (size_t)s->h; i++) {
		uint32_t p = s->px[i];
		unsigned char rgb[3] = { (unsigned char)((p >> 16) & 0xFF),
					 (unsigned char)((p >> 8) & 0xFF), (unsigned char)(p & 0xFF) };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
	return 0;
}

/* One square: the plate, then the mark centred in it with a margin that scales with the size. */
static int render(const char *path, int size, const struct mark_ink *ink, uint32_t plate,
		  int wave)
{
	uint32_t *px = malloc((size_t)size * (size_t)size * sizeof(uint32_t));
	if (!px) {
		fprintf(stderr, "mkmark: out of memory\n");
		return 1;
	}
	struct surface s;
	surf_init(&s, px, size, size, size);
	gui_fill_rect(&s, 0, 0, size, size, plate);
	int inset = size / 16;
	if (inset < 1)
		inset = 1;
	int m = size - 2 * inset;
	if (wave)
		mark_draw_wave(&s, inset, inset, m, ink);
	else
		mark_draw(&s, inset, inset, m, ink);
	int rc = write_ppm(path, &s);
	free(px);
	return rc;
}

/* The GitHub social preview: the mark, the wordmark and the version on one wide card. */
static int render_social(const char *path, int wave)
{
	enum { SW = 1280, SH = 640 };
	uint32_t *px = malloc((size_t)SW * SH * sizeof(uint32_t));
	if (!px) {
		fprintf(stderr, "mkmark: out of memory\n");
		return 1;
	}
	struct surface s;
	surf_init(&s, px, SW, SH, SW);
	gui_fill_rect(&s, 0, 0, SW, SH, 0x12202Eu);
	/* a quiet band behind the mark so the card reads as a card and not a crop */
	gui_fill_rect(&s, 0, SH - 8, SW, 8, 0x1B3E63u);
	int m = 360;
	if (wave)
		mark_draw_badge_wave(&s, 96, (SH - m) / 2, m, &mark_ink_bright, 0x0B1520u);
	else
		mark_draw_badge(&s, 96, (SH - m) / 2, m, &mark_ink_bright, 0x0B1520u);
	const char *word = mark_word(&s, 96 + m + 64, (SH - m) / 2 + 40, 8, SW - (96 + m + 64) - 64,
				     0xFFFFFFu, 0x0B1520u);
	mark_label(&s, 96 + m + 64, (SH - m) / 2 + 40 + 16 * 8 + 24, 4, emberix_version_label(),
		   0xFF8A1Eu, 0x0B1520u);
	fprintf(stderr, "mkmark: social preview, wordmark %s\n", word);
	int rc = write_ppm(path, &s);
	free(px);
	return rc;
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : "build/mark";
	const int sizes[5] = { 16, 32, 48, 256, 512 };
	char path[256];
	int rc = 0;
	for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		snprintf(path, sizeof(path), "%s/mark-%d.ppm", dir, sizes[i]);
		rc |= render(path, sizes[i], &mark_ink_dark, 0x1B3E63u, 0);
	}
	/* the flipped colourway, for the places that want the bright cloth on a dark page */
	const int flip[2] = { 256, 512 };
	for (unsigned i = 0; i < 2; i++) {
		snprintf(path, sizeof(path), "%s/mark-%d-flip.ppm", dir, flip[i]);
		rc |= render(path, flip[i], &mark_ink_bright, 0x12202Eu, 0);
	}
	snprintf(path, sizeof(path), "%s/social-preview.ppm", dir);
	rc |= render_social(path, 0);
	/* the waving mark, for the page and the wallpaper: same code, same sizes */
	const int wv[2] = { 256, 512 };
	for (unsigned i = 0; i < 2; i++) {
		snprintf(path, sizeof(path), "%s/mark-%d-wave.ppm", dir, wv[i]);
		rc |= render(path, wv[i], &mark_ink_dark, 0x1B3E63u, 1);
	}
	snprintf(path, sizeof(path), "%s/social-preview-wave.ppm", dir);
	rc |= render_social(path, 1);
	if (rc == 0)
		printf("mkmark: wrote the mark at 16, 32, 48, 256 and 512, the flipped 256 and 512, "
		       "and the social preview\n");
	return rc;
}
