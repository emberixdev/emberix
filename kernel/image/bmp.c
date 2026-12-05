/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "image.h"

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

enum img_err bmp_decode(const uint8_t *data, size_t n, struct image *out, uint32_t *pool,
                        size_t pool_px)
{
	if (!data || !out || !pool)
		return IMG_E_TOO_SMALL;
	if (n < 14 + 40)
		return IMG_E_TRUNCATED;
	if (data[0] != 'B' || data[1] != 'M')
		return IMG_E_MAGIC;
	uint32_t pixel_off = le32(data + 10);
	uint32_t hdr = le32(data + 14);
	if (hdr < 40 || (size_t)14 + (size_t)hdr > n)   /* size_t: 14u + hdr wraps for a huge hdr */
		return IMG_E_FORMAT;
	int32_t w = (int32_t)le32(data + 18);
	int32_t h = (int32_t)le32(data + 22);
	uint16_t planes = le16(data + 26);
	uint16_t bpp = le16(data + 28);
	uint32_t compression = le32(data + 30);
	uint32_t clr_used = le32(data + 46);

	if (planes != 1)
		return IMG_E_FORMAT;
	if (compression != 0)
		return IMG_E_UNSUPPORTED;
	if (w <= 0 || w > IMG_MAX_DIM)
		return IMG_E_FORMAT;
	if (h == (int32_t)0x80000000u)   /* -h would overflow; it is far over IMG_MAX_DIM anyway */
		return IMG_E_FORMAT;
	bool top_down = h < 0;
	if (h < 0)
		h = -h;
	if (h <= 0 || h > IMG_MAX_DIM)
		return IMG_E_FORMAT;
	if (bpp != 1 && bpp != 8 && bpp != 24 && bpp != 32)
		return IMG_E_UNSUPPORTED;
	if ((size_t)w * (size_t)h > pool_px)
		return IMG_E_NOSPACE;

	uint32_t palette[256];
	unsigned pal_count = 0;
	if (bpp <= 8) {
		pal_count = clr_used ? clr_used : (bpp == 1 ? 2u : 256u);
		if (pal_count > 256)
			return IMG_E_FORMAT;
		size_t pal_off = (size_t)14 + (size_t)hdr;
		if (pal_off + (size_t)pal_count * 4 > n)
			return IMG_E_TRUNCATED;
		for (unsigned i = 0; i < pal_count; i++) {
			const uint8_t *e = data + pal_off + i * 4;
			palette[i] = 0xFF000000u | ((uint32_t)e[2] << 16) | ((uint32_t)e[1] << 8) |
				     (uint32_t)e[0];
		}
	}

	uint32_t stride = ((uint32_t)w * bpp + 31u) / 32u * 4u;
	if (pixel_off > n || (size_t)pixel_off + (size_t)stride * (size_t)h > n)
		return IMG_E_TRUNCATED;

	out->w = w;
	out->h = h;
	out->px = pool;
	out->cap_px = pool_px;

	for (int y = 0; y < h; y++) {
		int row = top_down ? y : (h - 1 - y);
		const uint8_t *src = data + pixel_off + (size_t)row * stride;
		uint32_t *dst = pool + (size_t)y * (size_t)w;
		switch (bpp) {
		case 1:
			for (int x = 0; x < w; x++) {
				unsigned bit = (unsigned)(src[x / 8] >> (7 - (x & 7))) & 1u;
				dst[x] = bit < pal_count ? palette[bit] : 0xFF000000u;
			}
			break;
		case 8:
			for (int x = 0; x < w; x++)
				dst[x] = src[x] < pal_count ? palette[src[x]] : 0xFF000000u;
			break;
		case 24:
			for (int x = 0; x < w; x++) {
				const uint8_t *p = src + x * 3;
				dst[x] = 0xFF000000u | ((uint32_t)p[2] << 16) |
					 ((uint32_t)p[1] << 8) | (uint32_t)p[0];
			}
			break;
		default:
			for (int x = 0; x < w; x++) {
				const uint8_t *p = src + x * 4;
				dst[x] = ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) |
					 ((uint32_t)p[1] << 8) | (uint32_t)p[0];
			}
			break;
		}
	}
	return IMG_OK;
}
