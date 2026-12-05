/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "apimap.h"

#define FNV_INIT  0x811C9DC5u
#define FNV_PRIME 0x01000193u

static inline char fold_ascii(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

uint32_t apimap_hash_fold(const char *s, size_t n)
{
	uint32_t h = FNV_INIT;
	for (size_t i = 0; i < n; i++)
		h = (h ^ (uint8_t)fold_ascii(s[i])) * FNV_PRIME;
	return h;
}

const char *apimap_action_name(enum apimap_action a)
{
	switch (a) {
	case APIMAP_DENY: return "deny";
	case APIMAP_ROUTE: return "route";
	case APIMAP_SYNTH: return "synthesize";
	}
	return "?";
}

const char *apimap_err_str(enum apimap_err e)
{
	switch (e) {
	case APIMAP_E_OK: return "ok";
	case APIMAP_E_TOO_SMALL: return "table is smaller than its header";
	case APIMAP_E_MAGIC: return "not a FLUX API map (bad magic)";
	case APIMAP_E_VERSION: return "unsupported API-map version";
	case APIMAP_E_SIZE: return "recorded size does not match the data";
	case APIMAP_E_CHECKSUM: return "checksum mismatch: the map is corrupt or was edited";
	case APIMAP_E_LIMITS: return "map exceeds the kernel's call or slot limits";
	case APIMAP_E_LAYOUT: return "table or string section lies outside the data";
	case APIMAP_E_ENTRY: return "a call has an invalid action, flag or length";
	case APIMAP_E_STRING: return "a call points outside the string pool";
	case APIMAP_E_HASH: return "a call's stored hash does not match its name";
	case APIMAP_E_PLACEMENT: return "a call is stored where lookups cannot find it";
	case APIMAP_E_DUPLICATE: return "two calls have the same name";
	case APIMAP_E_COUNT: return "call count does not match the table";
	case APIMAP_E_SPARK: return "a route names a Spark call this kernel does not have";
	}
	return "unknown API-map error";
}

static bool nul_within(const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (s[i] == '\0')
			return true;
	return false;
}

/* A name is printable ASCII, not empty, and NUL-terminated inside the pool. */
static bool pool_string(const struct apimap *m, uint32_t off, uint32_t len)
{
	if (len == 0 || off >= m->size || len > 95)
		return false;
	if ((size_t)off + len >= m->size)
		return false;
	if (m->str[off + len] != '\0')
		return false;
	for (uint32_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)m->str[off + i];
		if (ch < 0x20 || ch == 0x7F)
			return false;
	}
	return true;
}

enum apimap_err apimap_load(struct apimap *m, const void *blob, size_t size)
{
	const uint8_t *b = blob;
	if (!b || size < FLXM_HDR_SIZE)
		return APIMAP_E_TOO_SMALL;
	struct flxm_header h;
	memcpy(&h, b, sizeof(h));
	if (memcmp(h.magic, FLXM_MAGIC, 4))
		return APIMAP_E_MAGIC;
	if (h.version != FLXM_VERSION || h.flags != 0)
		return APIMAP_E_VERSION;
	if (h.total_size != size)
		return APIMAP_E_SIZE;

	uint32_t sum = FNV_INIT;
	for (size_t i = 0; i < size; i++) {
		uint8_t c = (i >= 12 && i < 16) ? 0 : b[i];
		sum = (sum ^ c) * FNV_PRIME;
	}
	if (sum != h.checksum)
		return APIMAP_E_CHECKSUM;

	if (h.call_count == 0 || h.call_count > FLXM_MAX_CALLS)
		return APIMAP_E_LIMITS;
	if (h.slots < 8 || h.slots > FLXM_MAX_SLOTS || (h.slots & (h.slots - 1)) != 0)
		return APIMAP_E_LIMITS;
	if (h.slots < 2 * h.call_count)
		return APIMAP_E_LIMITS;
	if (h.table_off != FLXM_HDR_SIZE || h.strings_off != h.table_off + h.slots * FLXM_ENT_SIZE ||
	    (size_t)h.strings_off + h.strings_len != size)
		return APIMAP_E_LAYOUT;

	m->blob = b;
	m->size = size;
	m->tab = (const struct flxm_entry *)(const void *)(b + h.table_off);
	m->str = (const char *)(const void *)(b + h.strings_off);
	m->mask = h.slots - 1;
	m->calls = h.call_count;
	for (size_t i = 0; i < FLXM_NAME_MAX; i++)
		m->name[i] = h.name[i];
	m->name[FLXM_NAME_MAX] = '\0';
	if (h.api_off >= h.strings_len || !nul_within(m->str + h.api_off, h.strings_len - h.api_off))
		return APIMAP_E_STRING;
	m->api = m->str + h.api_off;

	uint32_t seen = 0;
	for (uint32_t i = 0; i <= m->mask; i++) {
		const struct flxm_entry *e = &m->tab[i];
		if (e->name_len == 0) {                       /* empty slot: hash and offsets must be zero */
			if (e->hash || e->name_off || e->action || e->spark || e->to_off || e->to_len || e->flags)
				return APIMAP_E_ENTRY;
			continue;
		}
		seen++;
		if (e->flags != 0 || e->action > APIMAP_SYNTH)
			return APIMAP_E_ENTRY;
		if (!pool_string(m, e->name_off, e->name_len) || !pool_string(m, e->to_off, e->to_len))
			return APIMAP_E_STRING;
		const char *nm = m->str + e->name_off;
		if (apimap_hash_fold(nm, e->name_len) != e->hash)
			return APIMAP_E_HASH;

		if (e->action == APIMAP_ROUTE) {
			const struct spark_call *c = spark_call_by_id(e->spark);
			if (!c)
				return APIMAP_E_SPARK;
			if (strlen(c->name) != e->to_len || memcmp(c->name, m->str + e->to_off, e->to_len))
				return APIMAP_E_SPARK;      /* the number and the name must agree */
		} else {
			if (e->spark != 0)
				return APIMAP_E_ENTRY;
			if (e->action == APIMAP_SYNTH && e->to_len > 31)
				return APIMAP_E_ENTRY;
			if (e->action == APIMAP_DENY && e->to_len > 96)
				return APIMAP_E_ENTRY;
		}

		/* Placement: walk the probe chain from home. Every earlier slot in the chain is
		 * occupied by a different name, so the table is unambiguous and every lookup ends. */
		uint32_t home = e->hash & m->mask;
		for (uint32_t k = home; k != i; k = (k + 1) & m->mask) {
			const struct flxm_entry *o = &m->tab[k];
			if (o->name_len == 0)
				return APIMAP_E_PLACEMENT;
			if (o->hash == e->hash && o->name_len == e->name_len &&
			    !memcmp(m->str + o->name_off, nm, e->name_len))
				return APIMAP_E_DUPLICATE;
		}
	}
	if (seen != h.call_count)
		return APIMAP_E_COUNT;
	return APIMAP_E_OK;
}

/* The pool keeps the name as written ("CreateFileW"); lookups compare folded. */
static bool name_matches(const char *stored, const char *folded, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (fold_ascii(stored[i]) != folded[i])
			return false;
	return true;
}

bool apimap_resolve(const struct apimap *m, const char *name, size_t len, struct apimap_result *r)
{
	if (!m || !name || len == 0 || len > 95)
		return false;
	char folded[95];
	for (size_t i = 0; i < len; i++)
		folded[i] = fold_ascii(name[i]);
	uint32_t h = apimap_hash_fold(folded, len);
	for (uint32_t i = h & m->mask, steps = 0; steps <= m->mask; i = (i + 1) & m->mask, steps++) {
		const struct flxm_entry *e = &m->tab[i];
		if (e->name_len == 0)
			return false;
		if (e->hash == h && e->name_len == len && name_matches(m->str + e->name_off, folded, len)) {
			if (r) {
				r->action = (enum apimap_action)e->action;
				r->spark = e->action == APIMAP_ROUTE ? spark_call_by_id(e->spark) : NULL;
				r->detail = m->str + e->to_off;
				r->detail_len = e->to_len;
			}
			return true;
		}
	}
	return false;
}
