/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "inflate.h"

const char *inflate_err_str(enum inflate_err e)
{
	switch (e) {
	case INFLATE_OK: return "ok";
	case INFLATE_E_DATA: return "the compressed stream is malformed";
	case INFLATE_E_NEED_MORE: return "the compressed stream ends early";
	case INFLATE_E_OVERFLOW: return "the output does not fit";
	case INFLATE_E_HEADER: return "not a zlib stream";
	}
	return "?";
}

struct bitr {
	const uint8_t *p;
	size_t n;
	size_t pos;
	uint32_t buf;
	unsigned cnt;
};

static bool need(struct bitr *b, unsigned n)
{
	while (b->cnt < n) {
		if (b->pos >= b->n)
			return false;
		b->buf |= (uint32_t)b->p[b->pos++] << b->cnt;
		b->cnt += 8;
	}
	return true;
}

static uint32_t getbits(struct bitr *b, unsigned n)
{
	if (n == 0)
		return 0;
	if (!need(b, n))
		return 0;
	uint32_t v = b->buf & ((1u << n) - 1);
	b->buf >>= n;
	b->cnt -= n;
	return v;
}

struct huff {
	uint16_t count[16];
	uint16_t symbol[288];
};

static int huff_build(struct huff *h, const uint8_t *lens, int n)
{
	memset(h->count, 0, sizeof(h->count));
	for (int i = 0; i < n; i++)
		h->count[lens[i]]++;
	if (h->count[0] == n)
		return 0;                       /* no codes: an empty table is legal */
	int left = 1;
	for (int len = 1; len < 16; len++) {
		left <<= 1;
		left -= h->count[len];
		if (left < 0)
			return -1;              /* over-subscribed */
	}
	uint16_t offs[16];
	offs[1] = 0;
	for (int len = 1; len < 15; len++)
		offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
	for (int i = 0; i < n; i++)
		if (lens[i])
			h->symbol[offs[lens[i]]++] = (uint16_t)i;
	return left;
}

static int huff_decode(struct bitr *b, const struct huff *h)
{
	int code = 0, first = 0, index = 0;
	for (int len = 1; len <= 15; len++) {
		if (!need(b, 1))
			return -1;
		code |= (int)getbits(b, 1);
		int count = h->count[len];
		if (code - first < count)
			return h->symbol[index + (code - first)];
		index += count;
		first += count;
		first <<= 1;
		code <<= 1;
	}
	return -1;
}

static const uint16_t len_base[29] = {
	3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
	35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const uint8_t len_extra[29] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
	3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const uint16_t dist_base[30] = {
	1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
	257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const uint8_t dist_extra[30] = {
	0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
	7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static enum inflate_err codes(struct bitr *b, const struct huff *lit, const struct huff *dist,
                              uint8_t *dst, size_t cap, size_t *out)
{
	size_t o = *out;
	for (;;) {
		int sym = huff_decode(b, lit);
		if (sym < 0)
			return INFLATE_E_DATA;
		if (sym < 256) {
			if (o >= cap)
				return INFLATE_E_OVERFLOW;
			dst[o++] = (uint8_t)sym;
			continue;
		}
		if (sym == 256)
			break;
		sym -= 257;
		if (sym >= 29)
			return INFLATE_E_DATA;
		uint32_t length = len_base[sym] + getbits(b, len_extra[sym]);
		int dsym = huff_decode(b, dist);
		if (dsym < 0 || dsym >= 30)
			return INFLATE_E_DATA;
		uint32_t d = dist_base[dsym] + getbits(b, dist_extra[dsym]);
		if (d > o)
			return INFLATE_E_DATA;   /* reaches before the start of the output */
		if (o + length > cap)
			return INFLATE_E_OVERFLOW;
		for (uint32_t i = 0; i < length; i++, o++)
			dst[o] = dst[o - d];
	}
	*out = o;
	return INFLATE_OK;
}

static void fixed_tables(struct huff *lit, struct huff *dist)
{
	uint8_t lens[288];
	int i = 0;
	for (; i < 144; i++) lens[i] = 8;
	for (; i < 256; i++) lens[i] = 9;
	for (; i < 280; i++) lens[i] = 7;
	for (; i < 288; i++) lens[i] = 8;
	(void)huff_build(lit, lens, 288);
	for (i = 0; i < 30; i++)
		lens[i] = 5;
	(void)huff_build(dist, lens, 30);
}

enum inflate_err inflate_raw(const uint8_t *src, size_t n, uint8_t *dst, size_t cap,
                             size_t *out_len)
{
	if (!src || !dst || !out_len)
		return INFLATE_E_DATA;
	struct bitr b = { src, n, 0, 0, 0 };
	size_t out = 0;
	bool last = false;
	while (!last) {
		if (!need(&b, 3))
			return INFLATE_E_NEED_MORE;
		last = getbits(&b, 1) != 0;
		unsigned type = getbits(&b, 2);
		if (type == 0) {
			/* stored: drop to a byte boundary and copy */
			b.buf = 0;
			b.cnt = 0;
			if (b.pos + 4 > n)
				return INFLATE_E_NEED_MORE;
			unsigned len = (unsigned)b.p[b.pos] | ((unsigned)b.p[b.pos + 1] << 8);
			unsigned nlen = (unsigned)b.p[b.pos + 2] | ((unsigned)b.p[b.pos + 3] << 8);
			b.pos += 4;
			if ((len ^ 0xFFFFu) != nlen)
				return INFLATE_E_DATA;
			if (b.pos + len > n)
				return INFLATE_E_NEED_MORE;
			if (out + len > cap)
				return INFLATE_E_OVERFLOW;
			memcpy(dst + out, b.p + b.pos, len);
			out += len;
			b.pos += len;
			continue;
		}
		if (type == 3)
			return INFLATE_E_DATA;
		struct huff lit, dist;
		if (type == 1) {
			fixed_tables(&lit, &dist);
		} else {
			/* dynamic: code lengths for the code-length alphabet, then the two tables */
			if (!need(&b, 14))
				return INFLATE_E_NEED_MORE;
			unsigned hlit = getbits(&b, 5) + 257;
			unsigned hdist = getbits(&b, 5) + 1;
			unsigned hclen = getbits(&b, 4) + 4;
			if (hlit > 286 || hdist > 30)
				return INFLATE_E_DATA;
			static const uint8_t order[19] = {
				16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
			};
			uint8_t lens[320];
			memset(lens, 0, sizeof(lens));
			for (unsigned i = 0; i < hclen; i++)
				lens[order[i]] = (uint8_t)getbits(&b, 3);
			struct huff cl;
			if (huff_build(&cl, lens, 19) < 0)
				return INFLATE_E_DATA;
			unsigned total = hlit + hdist;
			uint8_t all[320];
			memset(all, 0, sizeof(all));
			unsigned i = 0;
			while (i < total) {
				int sym = huff_decode(&b, &cl);
				if (sym < 0)
					return INFLATE_E_DATA;
				if (sym < 16) {
					all[i++] = (uint8_t)sym;
				} else if (sym == 16) {
					if (i == 0)
						return INFLATE_E_DATA;
					uint8_t prev = all[i - 1];
					unsigned rep = 3 + getbits(&b, 2);
					if (i + rep > total)
						return INFLATE_E_DATA;
					while (rep--)
						all[i++] = prev;
				} else if (sym == 17) {
					unsigned rep = 3 + getbits(&b, 3);
					if (i + rep > total)
						return INFLATE_E_DATA;
					while (rep--)
						all[i++] = 0;
				} else {
					unsigned rep = 11 + getbits(&b, 7);
					if (i + rep > total)
						return INFLATE_E_DATA;
					while (rep--)
						all[i++] = 0;
				}
			}
			if (all[256] == 0)
				return INFLATE_E_DATA;      /* no end-of-block code */
			if (huff_build(&lit, all, (int)hlit) < 0)
				return INFLATE_E_DATA;
			if (huff_build(&dist, all + hlit, (int)hdist) < 0)
				return INFLATE_E_DATA;
		}
		enum inflate_err e = codes(&b, &lit, &dist, dst, cap, &out);
		if (e != INFLATE_OK)
			return e;
	}
	*out_len = out;
	return INFLATE_OK;
}

uint32_t inflate_adler32(const uint8_t *p, size_t n)
{
	uint32_t a = 1, b = 0;
	for (size_t i = 0; i < n; i++) {
		a = (a + p[i]) % 65521u;
		b = (b + a) % 65521u;
	}
	return (b << 16) | a;
}

uint32_t inflate_crc32(uint32_t seed, const uint8_t *p, size_t n)
{
	uint32_t c = ~seed;
	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1)));
	}
	return ~c;
}

enum inflate_err inflate_zlib(const uint8_t *src, size_t n, uint8_t *dst, size_t cap,
                              size_t *out_len)
{
	if (!src || n < 6)
		return INFLATE_E_HEADER;
	unsigned cmf = src[0], flg = src[1];
	if ((cmf & 0x0F) != 8)
		return INFLATE_E_HEADER;                    /* deflate only */
	if (((cmf << 8) | flg) % 31 != 0)
		return INFLATE_E_HEADER;                    /* header check */
	if (flg & 0x20)
		return INFLATE_E_HEADER;                    /* a preset dictionary: not supported */
	size_t got = 0;
	enum inflate_err e = inflate_raw(src + 2, n - 2 - 4, dst, cap, &got);
	if (e != INFLATE_OK)
		return e;
	uint32_t want = ((uint32_t)src[n - 4] << 24) | ((uint32_t)src[n - 3] << 16) |
			((uint32_t)src[n - 2] << 8) | (uint32_t)src[n - 1];
	if (inflate_adler32(dst, got) != want)
		return INFLATE_E_DATA;
	*out_len = got;
	return INFLATE_OK;
}
