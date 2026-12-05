/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "inf.h"

static void add_error(struct inf_set *set, const char *what, const char *name)
{
	if (set->errors >= INF_MAX_ERRORS)
		return;
	unsigned i = set->errors++;
	if (name && name[0])
		ksnprintf(set->error[i], INF_ERROR_MAX, "%s: %s", what, name);
	else
		ksnprintf(set->error[i], INF_ERROR_MAX, "%s", what);
}

/* Copies at most cap bytes and says whether the whole value fit. A value that does not fit is a
 * refusal, not a truncation: a driver silently renamed would be worse than one refused. */
static bool copy_field(char *dst, size_t cap, const char *src, size_t len)
{
	if (len == 0 || len > cap)
		return false;
	memcpy(dst, src, len);
	dst[len] = '\0';
	return true;
}

static bool parse_u16(const char *s, size_t len, uint16_t *out)
{
	unsigned long v = 0;
	size_t i = 0;
	if (len == 0)
		return false;
	unsigned base = 10;
	if (len > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16;
		i = 2;
	}
	if (i >= len)
		return false;
	for (; i < len; i++) {
		char c = s[i];
		unsigned d;
		if (c >= '0' && c <= '9')
			d = (unsigned)(c - '0');
		else if (base == 16 && c >= 'a' && c <= 'f')
			d = 10u + (unsigned)(c - 'a');
		else if (base == 16 && c >= 'A' && c <= 'F')
			d = 10u + (unsigned)(c - 'A');
		else
			return false;
		v = v * base + d;
		if (v > 0xFFFFul)
			return false;
	}
	*out = (uint16_t)v;
	return true;
}

static bool parse_order(const char *s, size_t len, unsigned *out)
{
	unsigned v = 0;
	if (len == 0)
		return false;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		v = v * 10u + (unsigned)(s[i] - '0');
		if (v > 1000u)
			return false;
	}
	*out = v;
	return true;
}

static bool key_is(const char *k, size_t klen, const char *want)
{
	size_t wl = strlen(want);
	if (klen != wl)
		return false;
	for (size_t i = 0; i < wl; i++)
		if (k[i] != want[i])
			return false;
	return true;
}

/* Trims spaces and tabs at both ends. */
static void trim(const char **s, size_t *len)
{
	while (*len && (**s == ' ' || **s == '\t')) {
		(*s)++;
		(*len)--;
	}
	while (*len && ((*s)[*len - 1] == ' ' || (*s)[*len - 1] == '\t' ||
			(*s)[*len - 1] == '\r'))
		(*len)--;
}

unsigned inf_parse(struct inf_set *set, const char *text, size_t len, const char *source)
{
	if (!set || !text)
		return 0;
	const char *src = source ? source : "";
	size_t srclen = strlen(src);
	if (srclen > INF_NAME_MAX)
		srclen = INF_NAME_MAX;
	struct inf_driver cur;
	bool have = false;            /* a driver is open and not yet committed */
	unsigned added = 0;
	unsigned line_no = 0;
	bool in_driver = false;

	memset(&cur, 0, sizeof(cur));
	cur.vendor = 0xFFFFu;
	cur.device = 0xFFFFu;
	cur.class_code = 0xFFFFu;
	memcpy(cur.source, src, srclen);
	cur.source[srclen] = '\0';

	size_t i = 0;
	while (i < len) {
		size_t start = i;
		while (i < len && text[i] != '\n')
			i++;
		size_t line_len = i - start;
		if (i < len)
			i++;                     /* step over the newline */
		line_no++;
		const char *line = text + start;
		size_t n = line_len;
		trim(&line, &n);
		if (n == 0)
			continue;
		if (line[0] == ';' || line[0] == '#')
			continue;
		if (line[0] == '[') {
			/* a section header: [driver] is the one we read, anything else is
			 * somebody else's section and is skipped whole */
			size_t end = 1;
			while (end < n && line[end] != ']')
				end++;
			const char *name = line + 1;
			size_t name_len = end - 1;
			trim(&name, &name_len);
			if (have && in_driver) {
				/* commit what was open */
				if (cur.name[0] && cur.module[0]) {
					if (set->count < INF_MAX_DRIVERS) {
						set->drv[set->count++] = cur;
						added++;
					} else {
						add_error(set, "too many drivers", cur.name);
					}
				} else {
					add_error(set, "driver without name or module", cur.name);
				}
				have = false;
			}
			memset(&cur, 0, sizeof(cur));
			cur.vendor = 0xFFFFu;
			cur.device = 0xFFFFu;
			cur.class_code = 0xFFFFu;
			memcpy(cur.source, src, srclen);
			cur.source[srclen] = '\0';
			in_driver = key_is(name, name_len, "driver");
			have = true;
			continue;
		}
		const char *eq = NULL;
		for (size_t k = 0; k < n; k++)
			if (line[k] == '=') {
				eq = line + k;
				break;
			}
		if (!eq) {
			add_error(set, "line without =", NULL);
			continue;
		}
		size_t raw_klen = (size_t)(eq - line);
		const char *key = line;
		size_t klen = raw_klen;
		trim(&key, &klen);
		const char *val = eq + 1;
		size_t vlen = n - raw_klen - 1;
		trim(&val, &vlen);
		if (!in_driver)
			continue;             /* a key in a section we do not read */
		if (!have) {
			have = true;
			memset(&cur, 0, sizeof(cur));
			cur.vendor = 0xFFFFu;
			cur.device = 0xFFFFu;
			cur.class_code = 0xFFFFu;
			memcpy(cur.source, src, srclen);
			cur.source[srclen] = '\0';
		}
		if (key_is(key, klen, "name")) {
			if (!copy_field(cur.name, INF_NAME_MAX, val, vlen))
				add_error(set, "bad name", NULL);
		} else if (key_is(key, klen, "module")) {
			if (!copy_field(cur.module, INF_MODULE_MAX, val, vlen))
				add_error(set, "bad module", NULL);
		} else if (key_is(key, klen, "mode")) {
			if (!copy_field(cur.mode, INF_MODE_MAX, val, vlen))
				add_error(set, "bad mode", NULL);
		} else if (key_is(key, klen, "vendor")) {
			if (!parse_u16(val, vlen, &cur.vendor))
				add_error(set, "bad vendor id", NULL);
		} else if (key_is(key, klen, "device")) {
			if (!parse_u16(val, vlen, &cur.device))
				add_error(set, "bad device id", NULL);
		} else if (key_is(key, klen, "class")) {
			if (!parse_u16(val, vlen, &cur.class_code))
				add_error(set, "bad class code", NULL);
		} else if (key_is(key, klen, "order")) {
			if (!parse_order(val, vlen, &cur.order))
				add_error(set, "bad order", NULL);
		} else {
			add_error(set, "unknown key", NULL);
		}
	}
	if (have && in_driver) {
		if (cur.name[0] && cur.module[0]) {
			if (set->count < INF_MAX_DRIVERS) {
				set->drv[set->count++] = cur;
				added++;
			} else {
				add_error(set, "too many drivers", cur.name);
			}
		} else {
			add_error(set, "driver without name or module", cur.name);
		}
	}
	(void)line_no;
	return added;
}

static bool inf_matches(const struct inf_driver *d, uint16_t vendor, uint16_t device,
			uint16_t class_code)
{
	bool ids_any = d->vendor == 0xFFFFu && d->device == 0xFFFFu;
	if (!ids_any && (d->vendor != vendor || d->device != device))
		return false;
	if (d->class_code != 0xFFFFu && d->class_code != class_code)
		return false;
	return true;
}

const struct inf_driver *inf_match(const struct inf_set *set, uint16_t vendor, uint16_t device,
				   uint16_t class_code)
{
	if (!set)
		return NULL;
	const struct inf_driver *best = NULL;
	for (unsigned i = 0; i < set->count; i++) {
		const struct inf_driver *d = &set->drv[i];
		if (!inf_matches(d, vendor, device, class_code))
			continue;
		/* a driver naming the exact device wins over one matching only its class */
		bool exact = d->vendor == vendor && d->device == device;
		if (!best)
			best = d;
		else {
			bool best_exact = best->vendor == vendor && best->device == device;
			if (exact && !best_exact)
				best = d;
			else if (exact == best_exact && d->order < best->order)
				best = d;
		}
	}
	return best;
}

const struct inf_driver *inf_find(const struct inf_set *set, const char *name)
{
	if (!set || !name)
		return NULL;
	for (unsigned i = 0; i < set->count; i++)
		if (strcmp(set->drv[i].name, name) == 0)
			return &set->drv[i];
	return NULL;
}

size_t inf_format(const struct inf_driver *d, char *out, size_t cap)
{
	if (!d || !out || cap == 0)
		return 0;
	int n = ksnprintf(out, cap,
			  "; %s\n[driver]\nname=%s\nmodule=%s\nvendor=0x%04x\ndevice=0x%04x\n"
			  "class=0x%04x\norder=%u\n",
			  d->source[0] ? d->source : "installed by hand", d->name, d->module,
			  (unsigned)d->vendor, (unsigned)d->device, (unsigned)d->class_code,
			  d->order);
	if (n <= 0 || (size_t)n >= cap)
		return 0;
	size_t used = (size_t)n;
	if (d->mode[0]) {
		int m = ksnprintf(out + used, cap - used, "mode=%s\n", d->mode);
		if (m <= 0 || (size_t)m >= cap - used)
			return 0;
		used += (size_t)m;
	}
	return used;
}
