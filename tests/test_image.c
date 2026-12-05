/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The image library, against pictures this tree generates itself.
 *
 * Every picture is drawn from one formula (see tools/mkimages.py) and every decoded pixel is
 * compared with that formula here, so a decoder is checked against arithmetic rather than
 * against another decoder. The PNGs apply all five row filters between them, and the BMPs
 * cover 24-bit bottom-up, 24-bit top-down and 8-bit palette.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/image/image.h"
#include "../kernel/image/inflate.h"
#include "harness.h"

extern const uint8_t builtin_img_logo_bmp[];
extern const size_t builtin_img_logo_bmp_size;
extern const uint8_t builtin_img_icon_bmp[];
extern const size_t builtin_img_icon_bmp_size;
extern const uint8_t builtin_img_top_bmp[];
extern const size_t builtin_img_top_bmp_size;
extern const uint8_t builtin_img_ember_png[];
extern const size_t builtin_img_ember_png_size;
extern const uint8_t builtin_img_rgb_png[];
extern const size_t builtin_img_rgb_png_size;
extern const uint8_t builtin_img_gray_png[];
extern const size_t builtin_img_gray_png_size;

static uint32_t pool[128 * 128];

static uint32_t expect_rgb(int x, int y, int w, int h)
{
	uint32_t r = w > 1 ? (uint32_t)(x * 255 / (w - 1)) : 0;
	uint32_t g = h > 1 ? (uint32_t)(y * 255 / (h - 1)) : 0;
	uint32_t b = (w + h) > 2 ? (uint32_t)((x + y) * 255 / (w + h - 2)) : 0;
	return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static uint32_t expect_rgba(int x, int y, int w, int h)
{
	uint32_t a = (uint32_t)((x * 7 + y * 3) % 256);
	return (a << 24) | (expect_rgb(x, y, w, h) & 0x00FFFFFFu);
}

static int mismatches(const struct image *img, bool alpha)
{
	int bad = 0;
	for (int y = 0; y < img->h; y++)
		for (int x = 0; x < img->w; x++) {
			uint32_t want = alpha ? expect_rgba(x, y, img->w, img->h)
					      : expect_rgb(x, y, img->w, img->h);
			if (img->px[(size_t)y * img->w + x] != want)
				bad++;
		}
	return bad;
}

static enum img_err decode(const uint8_t *d, size_t n, struct image *img, size_t pool_px)
{
	return img_decode(d, n, img, pool, pool_px);
}

int main(void)
{
	CHECK(inflate_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926u);
	CHECK(inflate_adler32((const uint8_t *)"Wikipedia", 9) == 0x11E60398u);

	CHECK(img_detect(builtin_img_logo_bmp, builtin_img_logo_bmp_size) == IMG_FMT_BMP);
	CHECK(img_detect(builtin_img_ember_png, builtin_img_ember_png_size) == IMG_FMT_PNG);
	CHECK(img_detect("hello", 5) == IMG_FMT_UNKNOWN);
	CHECK(img_detect(NULL, 0) == IMG_FMT_UNKNOWN);
	CHECK_STR(img_format_name(IMG_FMT_PNG), "PNG");
	CHECK_STR(img_format_name(IMG_FMT_BMP), "BMP");
	CHECK_STR(img_err_str(IMG_OK), "ok");

	struct image img;

	enum img_err e = decode(builtin_img_logo_bmp, builtin_img_logo_bmp_size, &img, 128 * 128);
	CHECK(e == IMG_OK);
	if (e == IMG_OK) {
		CHECK(img.w == 64 && img.h == 48);
		CHECK(mismatches(&img, false) == 0);
	}

	e = decode(builtin_img_top_bmp, builtin_img_top_bmp_size, &img, 128 * 128);
	CHECK(e == IMG_OK);
	if (e == IMG_OK) {
		CHECK(img.w == 24 && img.h == 8);
		CHECK(mismatches(&img, false) == 0);
	}

	e = decode(builtin_img_icon_bmp, builtin_img_icon_bmp_size, &img, 128 * 128);
	CHECK(e == IMG_OK);
	if (e == IMG_OK) {
		CHECK(img.w == 16 && img.h == 16);
		int bad = 0;
		for (int y = 0; y < img.h; y++)
			for (int x = 0; x < img.w; x++) {
				unsigned idx = (unsigned)((x * 16 + y * 3) % 256);
				/* the palette entry is written as B=idx, G=idx/2, R=255-idx */
				uint32_t want = 0xFF000000u | ((255u - idx) << 16) |
						((idx / 2) << 8) | idx;
				if (img.px[(size_t)y * img.w + x] != want)
					bad++;
			}
		CHECK(bad == 0);
	}

	e = decode(builtin_img_ember_png, builtin_img_ember_png_size, &img, 128 * 128);
	CHECK(e == IMG_OK);
	if (e == IMG_OK) {
		CHECK(img.w == 64 && img.h == 48);
		CHECK(mismatches(&img, true) == 0);
	}

	e = decode(builtin_img_rgb_png, builtin_img_rgb_png_size, &img, 128 * 128);
	CHECK(e == IMG_OK);
	if (e == IMG_OK) {
		CHECK(img.w == 24 && img.h == 24);
		CHECK(mismatches(&img, false) == 0);
	}

	e = decode(builtin_img_gray_png, builtin_img_gray_png_size, &img, 128 * 128);
	CHECK(e == IMG_OK);
	if (e == IMG_OK) {
		CHECK(img.w == 32 && img.h == 32);
		int bad = 0;
		for (int y = 0; y < img.h; y++)
			for (int x = 0; x < img.w; x++) {
				uint32_t v = (uint32_t)(x * 255 / (img.w - 1));
				uint32_t want = 0xFF000000u | (v << 16) | (v << 8) | v;
				if (img.px[(size_t)y * img.w + x] != want)
					bad++;
			}
		CHECK(bad == 0);
	}

	/* refusals */
	CHECK(decode((const uint8_t *)"not an image at all", 18, &img, 128 * 128) == IMG_E_MAGIC);
	CHECK(decode(builtin_img_ember_png, builtin_img_ember_png_size / 2, &img, 128 * 128) ==
	      IMG_E_TRUNCATED);
	CHECK(decode(builtin_img_ember_png, 10, &img, 128 * 128) == IMG_E_TRUNCATED);

	uint8_t *copy = malloc(builtin_img_ember_png_size);
	memcpy(copy, builtin_img_ember_png, builtin_img_ember_png_size);
	copy[builtin_img_ember_png_size / 2] ^= 0x40;
	CHECK(decode(copy, builtin_img_ember_png_size, &img, 128 * 128) == IMG_E_CORRUPT);
	free(copy);

	CHECK(decode(builtin_img_ember_png, builtin_img_ember_png_size, &img, 10) ==
	      IMG_E_NOSPACE);
	CHECK(decode(builtin_img_logo_bmp, builtin_img_logo_bmp_size, &img, 10) == IMG_E_NOSPACE);

	uint8_t *bmp = malloc(builtin_img_logo_bmp_size);
	memcpy(bmp, builtin_img_logo_bmp, builtin_img_logo_bmp_size);
	bmp[30] = 1;                       /* biCompression = BI_RLE8 */
	CHECK(decode(bmp, builtin_img_logo_bmp_size, &img, 128 * 128) == IMG_E_UNSUPPORTED);

	memcpy(bmp, builtin_img_logo_bmp, builtin_img_logo_bmp_size);
	bmp[10] = 0xF0;                    /* bfOffBits far past the data */
	bmp[11] = 0x0F;
	CHECK(decode(bmp, builtin_img_logo_bmp_size, &img, 128 * 128) == IMG_E_TRUNCATED);

	bmp[0] = 'Z';
	CHECK(decode(bmp, builtin_img_logo_bmp_size, &img, 128 * 128) == IMG_E_MAGIC);

	/* regressions from tests/fuzz_parsers.c: -biHeight overflowed on INT32_MIN
	   (UBSan signed-overflow), and 14 + biSize wrapped for a huge header. */
	memcpy(bmp, builtin_img_logo_bmp, builtin_img_logo_bmp_size);
	bmp[22] = 0x00; bmp[23] = 0x00; bmp[24] = 0x00; bmp[25] = 0x80;  /* biHeight = INT32_MIN */
	CHECK(decode(bmp, builtin_img_logo_bmp_size, &img, 128 * 128) == IMG_E_FORMAT);

	memcpy(bmp, builtin_img_logo_bmp, builtin_img_logo_bmp_size);
	bmp[14] = 0xF0; bmp[15] = 0xFF; bmp[16] = 0xFF; bmp[17] = 0xFF;  /* biSize = 0xFFFFFFF0 */
	CHECK(decode(bmp, builtin_img_logo_bmp_size, &img, 128 * 128) == IMG_E_FORMAT);
	free(bmp);

	TEST_DONE();
}
