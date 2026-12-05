/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The image library: bytes in, pixels out.
 *
 * Decoders are pure functions over a byte buffer: no file system, no allocation, no
 * framebuffer. The caller hands in the compressed bytes and a pixel pool, and gets back a
 * width, a height and a buffer of 0xAARRGGBB pixels. That makes every decoder testable on the
 * host against images this tree generates itself, and it means a decoder that is wrong cannot
 * scribble anywhere it was not given.
 *
 * Supported today, and refused with a reason when it is not:
 *   BMP   uncompressed (BI_RGB), 1/8/24/32 bits per pixel, bottom-up and top-down
 *   PNG   non-interlaced, 8 bits per channel, greyscale, RGB and RGBA, all five row filters,
 *         every chunk CRC checked, the zlib Adler-32 checked
 */
#ifndef IMAGE_IMAGE_H
#define IMAGE_IMAGE_H

#include <emberix/types.h>

#define IMG_MAX_DIM 4096

struct image {
	int w, h;
	uint32_t *px;        /* 0xAARRGGBB, row-major, top-down */
	size_t cap_px;
};

enum img_format { IMG_FMT_UNKNOWN = 0, IMG_FMT_BMP, IMG_FMT_PNG };
enum img_err {
	IMG_OK = 0,
	IMG_E_TOO_SMALL,
	IMG_E_MAGIC,        /* not the format its first bytes claim */
	IMG_E_FORMAT,       /* the header is internally inconsistent */
	IMG_E_UNSUPPORTED,  /* a valid file using something this decoder does not do */
	IMG_E_TRUNCATED,    /* the data ends before the picture does */
	IMG_E_CORRUPT,      /* a checksum or a compressed stream that does not add up */
	IMG_E_NOSPACE,      /* the pixel pool is too small for the picture */
};
const char *img_err_str(enum img_err e);
const char *img_format_name(enum img_format f);

enum img_format img_detect(const void *data, size_t n);
/* Decode whatever the bytes are; BMP or PNG. */
enum img_err img_decode(const void *data, size_t n, struct image *out, uint32_t *pool,
                        size_t pool_px);

enum img_err bmp_decode(const uint8_t *data, size_t n, struct image *out, uint32_t *pool,
                        size_t pool_px);
enum img_err png_decode(const uint8_t *data, size_t n, struct image *out, uint32_t *pool,
                        size_t pool_px);

/* The largest raw (filtered) PNG data this build will decompress. */
#define PNG_RAW_MAX (384 * 1024)   /* fits a 400x300 RGB photo: 300 rows of (1200+1) bytes */

#endif
