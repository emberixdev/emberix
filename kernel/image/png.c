/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "image.h"
#include "inflate.h"

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) |
	       (uint32_t)p[3];
}

static const uint8_t png_sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };

/* Compressed and filtered data for one image at a time: the decoder is not reentrant, and a
 * fixed buffer keeps it out of the heap. PNG_RAW_MAX says how large a picture it will take. */
static uint8_t zdata[PNG_RAW_MAX];
static uint8_t raw[PNG_RAW_MAX];

static uint8_t paeth(int a, int b, int c)
{
	int p = a + b - c;
	int pa = p > a ? p - a : a - p;
	int pb = p > b ? p - b : b - p;
	int pc = p > c ? p - c : c - p;
	if (pa <= pb && pa <= pc)
		return (uint8_t)a;
	if (pb <= pc)
		return (uint8_t)b;
	return (uint8_t)c;
}

enum img_err png_decode(const uint8_t *data, size_t n, struct image *out, uint32_t *pool,
                        size_t pool_px)
{
	if (!data || !out || !pool)
		return IMG_E_TOO_SMALL;
	if (n < 8 + 25 + 12)
		return IMG_E_TRUNCATED;
	for (unsigned i = 0; i < 8; i++)
		if (data[i] != png_sig[i])
			return IMG_E_MAGIC;

	size_t pos = 8;
	bool have_ihdr = false, have_iend = false;
	uint32_t w = 0, h = 0;
	unsigned depth = 0, color = 0, interlace = 0;
	size_t idat_len = 0;

	while (pos + 12 <= n) {
		uint32_t len = be32(data + pos);
		const uint8_t *type = data + pos + 4;
		if (len > 0x7FFFFFFFu)
			return IMG_E_FORMAT;
		if (pos + 12 + len > n)
			return IMG_E_TRUNCATED;
		const uint8_t *body = data + pos + 8;
		uint32_t want = be32(data + pos + 8 + len);
		uint32_t got = inflate_crc32(0, type, (size_t)len + 4);
		if (want != got)
			return IMG_E_CORRUPT;

		if (!memcmp(type, "IHDR", 4)) {
			if (len != 13 || have_ihdr)
				return IMG_E_FORMAT;
			w = be32(body);
			h = be32(body + 4);
			depth = body[8];
			color = body[9];
			if (body[10] != 0 || body[11] != 0)
				return IMG_E_UNSUPPORTED;
			interlace = body[12];
			have_ihdr = true;
			if (w == 0 || h == 0 || w > IMG_MAX_DIM || h > IMG_MAX_DIM)
				return IMG_E_FORMAT;
		} else if (!memcmp(type, "IDAT", 4)) {
			if (!have_ihdr)
				return IMG_E_FORMAT;
			if (idat_len + len > sizeof(zdata))
				return IMG_E_UNSUPPORTED;
			memcpy(zdata + idat_len, body, len);
			idat_len += len;
		} else if (!memcmp(type, "IEND", 4)) {
			have_iend = true;
			break;
		}
		pos += 12 + (size_t)len;
	}
	if (!have_ihdr || !have_iend || idat_len == 0)
		return IMG_E_TRUNCATED;
	if (depth != 8)
		return IMG_E_UNSUPPORTED;
	if (color != 0 && color != 2 && color != 6)
		return IMG_E_UNSUPPORTED;
	if (interlace != 0)
		return IMG_E_UNSUPPORTED;
	unsigned channels = color == 0 ? 1u : color == 2 ? 3u : 4u;
	size_t stride = (size_t)w * channels;
	size_t need_raw = (size_t)h * (stride + 1);
	if (need_raw > sizeof(raw))
		return IMG_E_UNSUPPORTED;
	if ((size_t)w * (size_t)h > pool_px)
		return IMG_E_NOSPACE;

	size_t got_raw = 0;
	enum inflate_err ie = inflate_zlib(zdata, idat_len, raw, sizeof(raw), &got_raw);
	if (ie == INFLATE_E_OVERFLOW)
		return IMG_E_NOSPACE;
	if (ie != INFLATE_OK)
		return IMG_E_CORRUPT;
	if (got_raw != need_raw)
		return IMG_E_CORRUPT;

	/* undo the per-row filters, in place, row by row */
	uint8_t *prev = NULL;
	for (uint32_t y = 0; y < h; y++) {
		uint8_t *row = raw + (size_t)y * (stride + 1);
		unsigned filter = row[0];
		uint8_t *cur = row + 1;
		for (size_t i = 0; i < stride; i++) {
			int a = i >= channels ? cur[i - channels] : 0;
			int b = prev ? prev[i] : 0;
			int c = (prev && i >= channels) ? prev[i - channels] : 0;
			switch (filter) {
			case 0: break;
			case 1: cur[i] = (uint8_t)(cur[i] + a); break;
			case 2: cur[i] = (uint8_t)(cur[i] + b); break;
			case 3: cur[i] = (uint8_t)(cur[i] + ((a + b) >> 1)); break;
			case 4: cur[i] = (uint8_t)(cur[i] + paeth(a, b, c)); break;
			default: return IMG_E_CORRUPT;
			}
		}
		prev = cur;
	}

	out->w = (int)w;
	out->h = (int)h;
	out->px = pool;
	out->cap_px = pool_px;
	for (uint32_t y = 0; y < h; y++) {
		const uint8_t *cur = raw + (size_t)y * (stride + 1) + 1;
		uint32_t *dst = pool + (size_t)y * w;
		for (uint32_t x = 0; x < w; x++) {
			uint32_t r, g, b, a = 0xFF;
			if (channels == 1) {
				r = g = b = cur[x];
			} else if (channels == 3) {
				r = cur[x * 3 + 0];
				g = cur[x * 3 + 1];
				b = cur[x * 3 + 2];
			} else {
				r = cur[x * 4 + 0];
				g = cur[x * 4 + 1];
				b = cur[x * 4 + 2];
				a = cur[x * 4 + 3];
			}
			dst[x] = (a << 24) | (r << 16) | (g << 8) | b;
		}
	}
	return IMG_OK;
}
