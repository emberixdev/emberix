/* SPDX-License-Identifier: Apache-2.0 */
/*
 * MD5, written from RFC 1321's description of the algorithm. The K table is the spec's own
 * formula - floor(2^32 * abs(sin(i + 1))) - evaluated at build time by
 * `tools/mkmd5table.py` rather than transcribed by hand, so a wrong digit cannot creep in.
 *
 * It is here because a download has to prove its bytes: the shell's wget prints the digest of
 * what ended up on the disk, so the host can compare it with its own. MD5 is not a signature
 * and this is not a security boundary; it is a checksum that two machines agree on.
 */
#include <kernel.h>
#include "md5.h"

static const uint32_t K[64] = {
	0xD76AA478u, 0xE8C7B756u, 0x242070DBu, 0xC1BDCEEEu,
	0xF57C0FAFu, 0x4787C62Au, 0xA8304613u, 0xFD469501u,
	0x698098D8u, 0x8B44F7AFu, 0xFFFF5BB1u, 0x895CD7BEu,
	0x6B901122u, 0xFD987193u, 0xA679438Eu, 0x49B40821u,
	0xF61E2562u, 0xC040B340u, 0x265E5A51u, 0xE9B6C7AAu,
	0xD62F105Du, 0x02441453u, 0xD8A1E681u, 0xE7D3FBC8u,
	0x21E1CDE6u, 0xC33707D6u, 0xF4D50D87u, 0x455A14EDu,
	0xA9E3E905u, 0xFCEFA3F8u, 0x676F02D9u, 0x8D2A4C8Au,
	0xFFFA3942u, 0x8771F681u, 0x6D9D6122u, 0xFDE5380Cu,
	0xA4BEEA44u, 0x4BDECFA9u, 0xF6BB4B60u, 0xBEBFBC70u,
	0x289B7EC6u, 0xEAA127FAu, 0xD4EF3085u, 0x04881D05u,
	0xD9D4D039u, 0xE6DB99E5u, 0x1FA27CF8u, 0xC4AC5665u,
	0xF4292244u, 0x432AFF97u, 0xAB9423A7u, 0xFC93A039u,
	0x655B59C3u, 0x8F0CCC92u, 0xFFEFF47Du, 0x85845DD1u,
	0x6FA87E4Fu, 0xFE2CE6E0u, 0xA3014314u, 0x4E0811A1u,
	0xF7537E82u, 0xBD3AF235u, 0x2AD7D2BBu, 0xEB86D391u,
};

static const uint8_t S[64] = {
	 7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,  7, 12, 17, 22,
	 5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,  5,  9, 14, 20,
	 4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,  4, 11, 16, 23,
	 6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,  6, 10, 15, 21,
};

static uint32_t rol(uint32_t v, unsigned n)
{
	return (v << n) | (v >> (32 - n));
}

static void block(struct md5_ctx *c, const uint8_t *p)
{
	uint32_t m[16];
	for (unsigned i = 0; i < 16; i++)
		m[i] = (uint32_t)p[i * 4] | ((uint32_t)p[i * 4 + 1] << 8) |
		       ((uint32_t)p[i * 4 + 2] << 16) | ((uint32_t)p[i * 4 + 3] << 24);
	uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
	for (unsigned i = 0; i < 64; i++) {
		uint32_t f;
		unsigned g;
		if (i < 16) {
			f = (b & cc) | (~b & d);
			g = i;
		} else if (i < 32) {
			f = (d & b) | (~d & cc);
			g = (5 * i + 1) % 16;
		} else if (i < 48) {
			f = b ^ cc ^ d;
			g = (3 * i + 5) % 16;
		} else {
			f = cc ^ (b | ~d);
			g = (7 * i) % 16;
		}
		uint32_t tmp = d;
		d = cc;
		cc = b;
		b = b + rol(a + f + K[i] + m[g], S[i]);
		a = tmp;
	}
	c->h[0] += a;
	c->h[1] += b;
	c->h[2] += cc;
	c->h[3] += d;
}

void md5_init(struct md5_ctx *c)
{
	c->h[0] = 0x67452301u;
	c->h[1] = 0xEFCDAB89u;
	c->h[2] = 0x98BADCFEu;
	c->h[3] = 0x10325476u;
	c->bytes = 0;
	c->fill = 0;
}

void md5_update(struct md5_ctx *c, const void *data, size_t len)
{
	const uint8_t *p = data;
	c->bytes += (uint64_t)len;
	while (len) {
		size_t n = 64 - c->fill;
		if (n > len)
			n = len;
		memcpy(c->buf + c->fill, p, n);
		c->fill += n;
		p += n;
		len -= n;
		if (c->fill == 64) {
			block(c, c->buf);
			c->fill = 0;
		}
	}
}

void md5_final(struct md5_ctx *c, uint8_t out[16])
{
	uint64_t bits = c->bytes * 8u;
	uint8_t pad[72];
	size_t padlen = (c->fill < 56) ? 56 - c->fill : 120 - c->fill;
	memset(pad, 0, sizeof pad);
	pad[0] = 0x80;
	for (unsigned i = 0; i < 8; i++)
		pad[padlen + i] = (uint8_t)(bits >> (8 * i));
	md5_update(c, pad, padlen + 8);
	for (unsigned i = 0; i < 4; i++) {
		out[i * 4] = (uint8_t)c->h[i];
		out[i * 4 + 1] = (uint8_t)(c->h[i] >> 8);
		out[i * 4 + 2] = (uint8_t)(c->h[i] >> 16);
		out[i * 4 + 3] = (uint8_t)(c->h[i] >> 24);
	}
}

void md5_hex(const uint8_t d[16], char out[33])
{
	const char *hex = "0123456789abcdef";
	for (unsigned i = 0; i < 16; i++) {
		out[i * 2] = hex[d[i] >> 4];
		out[i * 2 + 1] = hex[d[i] & 15];
	}
	out[32] = '\0';
}
