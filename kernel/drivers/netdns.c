/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "netdns.h"

static size_t slen(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}

size_t dns_build_query(uint8_t *out, size_t cap, uint16_t id, const char *name)
{
	if (!out || !name || cap < 12 + 5)
		return 0;
	size_t nl = slen(name);
	if (nl == 0 || nl >= DNS_NAME_MAX)
		return 0;
	uint8_t hdr[12] = { (uint8_t)(id >> 8), (uint8_t)id, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0 };
	memcpy(out, hdr, 12);
	size_t o = 12;
	size_t start = 0;
	for (size_t i = 0; i <= nl; i++) {
		if (i < nl && name[i] != '.')
			continue;
		size_t lab = i - start;
		if (lab == 0 || lab > 63 || o + 1 + lab >= cap)
			return 0;
		out[o++] = (uint8_t)lab;
		memcpy(out + o, name + start, lab);
		o += lab;
		start = i + 1;
	}
	if (o + 5 > cap)
		return 0;
	out[o++] = 0;                    /* root label */
	out[o++] = 0;
	out[o++] = 1;                    /* QTYPE A */
	out[o++] = 0;
	out[o++] = 1;                    /* QCLASS IN */
	return o;
}

/* Read a name at `at`, following compression pointers. Returns the offset just past the name as
 * it appears at `at`, or 0 when the name is malformed or loops. */
static size_t read_name(const uint8_t *m, size_t len, size_t at, char *out, size_t cap)
{
	size_t o = at, hops = 0, w = 0;
	for (;;) {
		if (o >= len)
			return 0;
		uint8_t l = m[o];
		if ((l & 0xC0) == 0xC0) {
			if (o + 1 >= len || ++hops > 16)
				return 0;
			size_t p = ((size_t)(l & 0x3F) << 8) | m[o + 1];
			if (p >= o)              /* only backwards: a pointer that does not is a loop */
				return 0;
			if (at == o)
				at = o + 2;      /* where the name continues after the pointer */
			o = p;
			continue;
		}
		if (l & 0xC0)
			return 0;                /* 0x40 and 0x80 are not name label forms */
		if (o + 1 + l > len)
			return 0;
		if (l == 0) {
			if (out && cap) {
				if (w >= cap)
					return 0;
				out[w] = '\0';
			}
			return at == o ? o + 1 : at;
		}
		if (out) {
			if (w + l + 2 > cap)
				return 0;
			if (w)
				out[w++] = '.';
			memcpy(out + w, m + o + 1, l);
			w += l;
		}
		o += 1 + l;
		if (at == o - 1 - l)
			at = o;
	}
}

bool dns_parse_reply(const uint8_t *m, size_t len, uint16_t id, uint32_t *ip, const char **why)
{
	if (why)
		*why = "not read";
	if (!m || !ip || len < 12)
		return false;
	if ((((uint16_t)m[0] << 8) | m[1]) != id) {
		if (why)
			*why = "another query's id";
		return false;
	}
	if (!(m[2] & 0x80)) {
		if (why)
			*why = "not a reply";
		return false;
	}
	if (m[3] & 0x0F) {
		if (why)
			*why = "the server returned an error";
		return false;
	}
	unsigned qd = ((unsigned)m[4] << 8) | m[5];
	unsigned an = ((unsigned)m[6] << 8) | m[7];
	if (an == 0) {
		if (why)
			*why = "no answers";
		return false;
	}
	size_t o = 12;
	for (unsigned i = 0; i < qd; i++) {      /* skip the question section */
		o = read_name(m, len, o, 0, 0);
		if (!o || o + 4 > len)
			return false;
		o += 4;
	}
	for (unsigned i = 0; i < an; i++) {
		o = read_name(m, len, o, 0, 0);
		if (!o || o + 10 > len)
			return false;
		unsigned type = ((unsigned)m[o] << 8) | m[o + 1];
		unsigned cls = ((unsigned)m[o + 2] << 8) | m[o + 3];
		unsigned rdlen = ((unsigned)m[o + 8] << 8) | m[o + 9];
		o += 10;
		if (o + rdlen > len)
			return false;
		if (type == 1 && cls == 1 && rdlen == 4) {
			*ip = ((uint32_t)m[o] << 24) | ((uint32_t)m[o + 1] << 16) |
			      ((uint32_t)m[o + 2] << 8) | m[o + 3];
			if (why)
				*why = "ok";
			return true;
		}
		o += rdlen;                      /* a CNAME or anything else: keep looking */
	}
	if (why)
		*why = "no A record in the answer";
	return false;
}
