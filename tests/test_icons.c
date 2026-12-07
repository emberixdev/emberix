/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The icon set: every embedded icon decodes with the kernel's own PNG decoder, has the size
 * the set promises, keeps its transparent corners, and has the colours its design names.
 */
#include <stdio.h>
#include "../kernel/gui/icons.h"
#include "harness.h"

static uint32_t px(const struct image *img, int x, int y)
{
	return img->px[(size_t)y * (size_t)img->w + (size_t)x];
}

int main(void)
{
	CHECK(icons_init() == ICON_PACK_ENTRIES);

	for (unsigned i = 0; i < ICON_COUNT; i++) {
		const struct image *img = icon_image((enum gui_icon)i);
		CHECK(img->px != NULL);
		int want = i == ICON_MARK_LARGE ? 32 : 16;
		CHECK(img->w == want && img->h == want);
		/* every icon keeps at least one fully transparent corner pixel */
		CHECK((px(img, 0, 0) >> 24) == 0 || (px(img, img->w - 1, 0) >> 24) == 0 ||
		      (px(img, 0, img->h - 1) >> 24) == 0);
		/* and every icon has a solid centre, except the coil of the snake, whose middle is
		 * the hole the body winds around */
		if (i != ICON_SNAKE)
			CHECK((px(img, img->w / 2, img->h / 2) >> 24) > 200);
	}
	CHECK(icon_image(ICON_COUNT)->px == NULL);      /* out of range stays empty */
	CHECK(icon_image(-1)->px == NULL);

	/* the folder is yellow in the middle of its body */
	const struct image *folder = icon_image(ICON_FOLDER);
	uint32_t f = px(folder, 8, 10);
	CHECK(((f >> 16) & 0xFF) > 200 && ((f >> 8) & 0xFF) > 150 && (f & 0xFF) < 120);

	/* the file page is white where its text is not */
	const struct image *file = icon_image(ICON_FILE);
	uint32_t pg = px(file, 5, 2);
	CHECK(((pg >> 16) & 0xFF) > 220 && (pg & 0xFF) > 220);

	/* the picture has a green hill */
	const struct image *pic = icon_image(ICON_PICTURE);
	uint32_t hill = px(pic, 10, 12);
	CHECK(((hill >> 8) & 0xFF) > ((hill >> 16) & 0xFF));

	/* the program and the library have their title colours */
	uint32_t pt = px(icon_image(ICON_PROGRAM), 8, 3);
	CHECK((pt & 0xFF) > 150 && ((pt >> 16) & 0xFF) < 150);          /* blue */
	uint32_t lt = px(icon_image(ICON_LIBRARY), 8, 3);
	CHECK(((lt >> 16) & 0xFF) > 80 && (lt & 0xFF) > 120);          /* purple */

	/* the warning triangle is yellow above a dark mark */
	uint32_t tri = px(icon_image(ICON_WARNING), 8, 4);
	CHECK(((tri >> 16) & 0xFF) > 200 && ((tri >> 8) & 0xFF) > 150);

	/* the mark is orange with a bright core */
	const struct image *mark = icon_image(ICON_MARK);
	uint32_t tile = px(mark, 2, 12);
	CHECK(((tile >> 16) & 0xFF) > 200 && ((tile >> 8) & 0xFF) < 150);
	uint32_t core = px(mark, 8, 6);
	CHECK(((core >> 16) & 0xFF) > 240 && (core & 0xFF) > 180);
	const struct image *big = icon_image(ICON_MARK_LARGE);
	CHECK((px(big, 16, 12) >> 24) == 0xFF);

	/* decoding again is harmless */
	CHECK(icons_init() == ICON_PACK_ENTRIES);

	TEST_DONE();
}
