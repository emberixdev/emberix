/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "route.h"

#define FNV_INIT  0x811C9DC5u
#define FNV_PRIME 0x01000193u

static inline uint32_t fnv(uint32_t h, char c) { return (h ^ (uint8_t)path_fold(c)) * FNV_PRIME; }

uint32_t route_hash_fold(const char *s, size_t n)
{
	uint32_t h = FNV_INIT;
	for (size_t i = 0; i < n; i++)
		h = fnv(h, s[i]);
	return h;
}

const char *route_err_str(enum route_err e)
{
	switch (e) {
	case ROUTE_E_OK: return "ok";
	case ROUTE_E_TOO_SMALL: return "table is smaller than its header";
	case ROUTE_E_MAGIC: return "not a FLUX route table (bad magic)";
	case ROUTE_E_VERSION: return "unsupported route-table version";
	case ROUTE_E_SIZE: return "recorded size does not match the data";
	case ROUTE_E_CHECKSUM: return "checksum mismatch: the table is corrupt or was edited";
	case ROUTE_E_LIMITS: return "table exceeds the kernel's rule or slot limits";
	case ROUTE_E_LAYOUT: return "table or string section lies outside the data";
	case ROUTE_E_ENTRY: return "a rule has an invalid kind, action or flag";
	case ROUTE_E_STRING: return "a rule points outside the string pool";
	case ROUTE_E_PATH: return "a rule contains an invalid path or target";
	case ROUTE_E_HASH: return "a rule's stored hash does not match its path";
	case ROUTE_E_PLACEMENT: return "a rule is stored where lookups cannot find it";
	case ROUTE_E_DUPLICATE: return "two rules have the same pattern";
	case ROUTE_E_COUNT: return "rule count does not match the table";
	}
	return "unknown route-table error";
}

static bool known_root(const char *s, size_t n)
{
	static const char *const roots[] = { "core", "apps", "shapes", "home", "drives", "settings", "temp" };
	size_t c = 0;
	while (c < n && s[c] != '/')
		c++;
	for (size_t i = 0; i < ARRAY_SIZE(roots); i++) {
		size_t l = strlen(roots[i]);
		if (l != c)
			continue;
		size_t k = 0;
		while (k < l && path_fold(s[k]) == roots[i][k])
			k++;
		if (k == l)
			return true;
	}
	return false;
}

/* Syntax check shared by prefixes and targets: normalized, no '.'/'..', depth and length limits. */
static bool valid_path_syntax(const char *s, size_t n, bool *has_upper, uint8_t *depth)
{
	if (n > PATH_MAX_LEN)
		return false;
	size_t comps = 0, i = 0;
	*has_upper = false;
	while (i < n) {
		size_t st = i;
		while (i < n && s[i] != '/') {
			unsigned char ch = (unsigned char)s[i];
			if (ch < 0x20 || ch == 0x7F || ch == '\\')
				return false;
			if (ch >= 'A' && ch <= 'Z')
				*has_upper = true;
			i++;
		}
		size_t cl = i - st;
		if (cl == 0)
			return false;                           /* empty component: "//", leading or trailing '/' */
		if ((cl == 1 && s[st] == '.') || (cl == 2 && s[st] == '.' && s[st + 1] == '.'))
			return false;
		if (++comps > PATH_MAX_DEPTH)
			return false;
		i++;
		if (i == n && s[n - 1] == '/')
			return false;
	}
	*depth = (uint8_t)comps;
	return true;
}

bool route_valid_target(const char *s, size_t n)
{
	bool up;
	uint8_t d;
	return n > 0 && valid_path_syntax(s, n, &up, &d) && known_root(s, n);
}

static bool same_key(const struct flxt_entry *a, const struct flxt_entry *b, const char *str)
{
	return a->kind == b->kind && a->hash == b->hash && a->prefix_len == b->prefix_len &&
	       !memcmp(str + a->prefix_off, str + b->prefix_off, a->prefix_len);
}

enum route_err route_table_load(struct route_table *t, const void *blob, size_t size)
{
	const uint8_t *b = blob;
	if (!b || size < FLXT_HDR_SIZE)
		return ROUTE_E_TOO_SMALL;
	struct flxt_header h;
	memcpy(&h, b, sizeof(h));
	if (memcmp(h.magic, FLXT_MAGIC, 4))
		return ROUTE_E_MAGIC;
	if (h.version != FLXT_VERSION || h.flags != 0)
		return ROUTE_E_VERSION;
	if (h.total_size != size)
		return ROUTE_E_SIZE;

	uint32_t sum = FNV_INIT;
	for (size_t i = 0; i < size; i++) {
		uint8_t c = (i >= 12 && i < 16) ? 0 : b[i];
		sum = (sum ^ c) * FNV_PRIME;
	}
	if (sum != h.checksum)
		return ROUTE_E_CHECKSUM;

	if (h.rule_count > FLXT_MAX_RULES || h.slots < 8 || h.slots > FLXT_MAX_SLOTS ||
	    (h.slots & (h.slots - 1)) || h.slots < 2 * h.rule_count)
		return ROUTE_E_LIMITS;
	uint64_t tab_end = (uint64_t)h.table_off + (uint64_t)h.slots * FLXT_ENT_SIZE;
	if (h.table_off < FLXT_HDR_SIZE || tab_end > size || h.strings_off < tab_end ||
	    (uint64_t)h.strings_off + h.strings_len != size)
		return ROUTE_E_LAYOUT;
	if (h.name[31] != 0)
		return ROUTE_E_STRING;
	if (h.strings_len && b[size - 1] != 0)
		return ROUTE_E_STRING;

	const char *str = (const char *)b + h.strings_off;
	/* Entries are packed (alignment 1), so this pointer is valid at any offset on x86-64. */
	const struct flxt_entry *tab = (const struct flxt_entry *)(const void *)(b + h.table_off);
	uint32_t mask = h.slots - 1, used = 0;

	for (uint32_t s = 0; s < h.slots; s++) {
		const struct flxt_entry *e = &tab[s];
		if (e->kind == RT_KIND_EMPTY) {
			static const uint8_t zero[FLXT_ENT_SIZE];
			if (memcmp(e, zero, sizeof(zero)))
				return ROUTE_E_ENTRY;
			continue;
		}
		used++;
		if (e->kind > RT_KIND_PREFIX || e->action > ROUTE_SYNTH || (e->flags & ~(RT_F_LAYERED | RT_F_STAR)))
			return ROUTE_E_ENTRY;
		if ((e->flags & RT_F_LAYERED) && e->action != ROUTE_ROUTE)
			return ROUTE_E_ENTRY;
		if ((e->flags & RT_F_STAR) && e->action != ROUTE_ROUTE)
			return ROUTE_E_ENTRY;

		/* prefix string */
		if ((uint64_t)e->prefix_off + e->prefix_len + 1 > h.strings_len || str[e->prefix_off + e->prefix_len])
			return ROUTE_E_STRING;
		bool up;
		uint8_t depth = 0;
		if (e->prefix_len == 0) {
			if (e->kind != RT_KIND_PREFIX)
				return ROUTE_E_PATH;                /* only the catch-all "*" may be empty */
			up = false;
		} else if (!valid_path_syntax(str + e->prefix_off, e->prefix_len, &up, &depth)) {
			return ROUTE_E_PATH;
		}
		if (up || depth != e->depth)
			return ROUTE_E_PATH;                       /* stored prefixes are lower case */
		if (e->hash != route_hash_fold(str + e->prefix_off, e->prefix_len))
			return ROUTE_E_HASH;

		/* target */
		if (e->action == ROUTE_ROUTE) {
			if ((uint64_t)e->to_off + e->to_len + 1 > h.strings_len || str[e->to_off + e->to_len])
				return ROUTE_E_STRING;
			if (!route_valid_target(str + e->to_off, e->to_len))
				return ROUTE_E_PATH;
		} else if (e->action == ROUTE_DENY) {
			if (e->to_len || e->to_off)
				return ROUTE_E_ENTRY;
		} else {                                          /* synthesize: provider name, may be empty */
			if (e->to_len > 32 || ((uint64_t)e->to_off + e->to_len + 1 > h.strings_len && e->to_len))
				return ROUTE_E_STRING;
			if (e->to_len) {
				if (str[e->to_off + e->to_len])
					return ROUTE_E_STRING;
				for (uint32_t i = 0; i < e->to_len; i++) {
					unsigned char ch = (unsigned char)str[e->to_off + i];
					if (ch < 0x21 || ch == 0x7F || ch == '/')
						return ROUTE_E_PATH;
				}
			} else if (e->to_off) {
				return ROUTE_E_ENTRY;
			}
		}

		/* placement: reachable from its home slot with no gap, and not a duplicate pattern */
		uint32_t i = e->hash & mask;
		for (uint32_t steps = 0; i != s; steps++) {
			if (steps >= h.slots || tab[i].kind == RT_KIND_EMPTY)
				return ROUTE_E_PLACEMENT;
			if (same_key(&tab[i], e, str))
				return ROUTE_E_DUPLICATE;
			i = (i + 1) & mask;
		}
	}
	if (used != h.rule_count)
		return ROUTE_E_COUNT;

	t->blob = b;
	t->size = size;
	t->tab = tab;
	t->str = str;
	t->mask = mask;
	t->rules = h.rule_count;
	memcpy(t->name, h.name, 32);
	t->name[32] = 0;
	return ROUTE_E_OK;
}

static const struct flxt_entry *probe(const struct route_table *t, uint32_t h, size_t len,
				      const char *path, uint8_t kind)
{
	uint32_t i = h & t->mask;
	for (uint32_t n = 0; n <= t->mask; n++) {
		const struct flxt_entry *e = &t->tab[i];
		if (e->kind == RT_KIND_EMPTY)
			return NULL;
		if (e->kind == kind && e->hash == h && e->prefix_len == len) {
			const char *p = t->str + e->prefix_off;
			size_t k = 0;
			while (k < len && p[k] == path_fold(path[k]))
				k++;
			if (k == len)
				return e;
		}
		i = (i + 1) & t->mask;
	}
	return NULL;
}

static bool is_core(const char *s, size_t n)
{
	static const char core[] = "core";
	if (n < 4)
		return false;
	for (size_t i = 0; i < 4; i++)
		if (path_fold(s[i]) != core[i])
			return false;
	return n == 4 || s[4] == '/';
}

bool route_lookup(const struct route_table *t, const char *path, size_t len, unsigned access,
		  struct route_result *r, char *target, size_t tsize)
{
	r->action = ROUTE_DENY;
	r->flags = 0;
	r->synth = "";
	r->target_len = 0;
	r->reason = "no rule matched: Shapes are default-deny";
	if (tsize)
		target[0] = 0;

	uint32_t h = FNV_INIT;
	const struct flxt_entry *best = probe(t, h, 0, path, RT_KIND_PREFIX);
	size_t best_len = 0;
	for (size_t i = 0; i < len; i++) {
		if (path[i] == '/') {
			const struct flxt_entry *e = probe(t, h, i, path, RT_KIND_PREFIX);
			if (e) {
				best = e;
				best_len = i;
			}
		}
		h = fnv(h, path[i]);
	}
	const struct flxt_entry *e = probe(t, h, len, path, RT_KIND_EXACT);
	if (e) {
		best = e;
		best_len = len;
	} else if ((e = probe(t, h, len, path, RT_KIND_PREFIX))) {
		best = e;
		best_len = len;
	}
	if (!best)
		return true;

	switch ((enum route_action)best->action) {
	case ROUTE_DENY:
		r->reason = "denied by a Shape rule";
		return true;
	case ROUTE_SYNTH:
		r->action = ROUTE_SYNTH;
		r->synth = best->to_len ? t->str + best->to_off : "";
		r->reason = "synthesized: the app gets a stand-in that exists only inside its Cup";
		return true;
	case ROUTE_ROUTE:
		break;
	}

	const char *to = t->str + best->to_off;
	size_t tl = best->to_len;
	const char *rest = path + best_len;
	size_t restlen = len - best_len;
	if (restlen && *rest == '/') {
		rest++;
		restlen--;
	}
	bool star = (best->flags & RT_F_STAR) && best->kind == RT_KIND_PREFIX && restlen;
	size_t need = 1 + tl + (star ? 1 + restlen : 0);
	if (need >= tsize || need > PATH_MAX_LEN + 1) {
		r->reason = "target buffer too small";
		return false;
	}
	size_t o = 0;
	target[o++] = '/';
	memcpy(target + o, to, tl);
	o += tl;
	if (star) {
		target[o++] = '/';
		memcpy(target + o, rest, restlen);
		o += restlen;
	}
	target[o] = 0;

	if ((access & ACCESS_WRITE) && is_core(target + 1, o - 1)) {
		target[0] = 0;
		r->reason = "PROHIBITED: /Core is read-only to every Cup (policy floor)";
		return true;                                       /* stays DENY */
	}
	r->action = ROUTE_ROUTE;
	r->flags = best->flags & RT_F_LAYERED;
	r->target_len = o;
	r->reason = "routed to the real resource";
	return true;
}
