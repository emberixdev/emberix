/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "image.h"

const char *img_err_str(enum img_err e)
{
	switch (e) {
	case IMG_OK: return "ok";
	case IMG_E_TOO_SMALL: return "the file is too small to hold a header";
	case IMG_E_MAGIC: return "not the format its first bytes claim";
	case IMG_E_FORMAT: return "the header does not add up";
	case IMG_E_UNSUPPORTED: return "a valid file using something this decoder does not do";
	case IMG_E_TRUNCATED: return "the data ends before the picture does";
	case IMG_E_CORRUPT: return "a checksum or compressed stream does not add up";
	case IMG_E_NOSPACE: return "the pixel pool is too small for this picture";
	}
	return "?";
}

const char *img_format_name(enum img_format f)
{
	switch (f) {
	case IMG_FMT_BMP: return "BMP";
	case IMG_FMT_PNG: return "PNG";
	default: return "unknown";
	}
}

enum img_format img_detect(const void *data, size_t n)
{
	const uint8_t *p = (const uint8_t *)data;
	if (!p || n < 8)
		return IMG_FMT_UNKNOWN;
	if (p[0] == 'B' && p[1] == 'M')
		return IMG_FMT_BMP;
	if (p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G')
		return IMG_FMT_PNG;
	return IMG_FMT_UNKNOWN;
}

enum img_err img_decode(const void *data, size_t n, struct image *out, uint32_t *pool,
                        size_t pool_px)
{
	enum img_format f = img_detect(data, n);
	switch (f) {
	case IMG_FMT_BMP:
		return bmp_decode((const uint8_t *)data, n, out, pool, pool_px);
	case IMG_FMT_PNG:
		return png_decode((const uint8_t *)data, n, out, pool, pool_px);
	default:
		return IMG_E_MAGIC;
	}
}
