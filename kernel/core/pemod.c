/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pemod.h"

#define PEMOD_FORWARD_MAX 8

static struct pemod mods[PEMOD_MAX];
static int count;
static char why[96];

const char *pemod_why(void)
{
	return why;
}

static void why_set(const char *s)
{
	size_t i = 0;
	if (!s)
		s = "";
	while (s[i] && i + 1 < sizeof why) {
		why[i] = s[i];
		i++;
	}
	why[i] = '\0';
}

void pemod_why_set(const char *s)
{
	why_set(s);
}

static char fold(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static void name_set(char *dst, const char *src)
{
	size_t i = 0;
	while (src && src[i] && i < PEMOD_NAME_MAX) {
		dst[i] = fold(src[i]);
		i++;
	}
	dst[i] = '\0';
	/* a name without an extension is the same module: "kernel32" is "kernel32.dll" */
	if (i > 4 && i < PEMOD_NAME_MAX) {
		bool has = dst[i - 4] == '.' && dst[i - 3] == 'd' && dst[i - 2] == 'l' &&
			   dst[i - 1] == 'l';
		if (!has) {
			dst[i++] = '.';
			dst[i++] = 'd';
			dst[i++] = 'l';
			dst[i++] = 'l';
			dst[i] = '\0';
		}
	}
}

void pemod_reset(void)
{
	memset(mods, 0, sizeof(mods));
	count = 0;
	why[0] = '\0';
}

int pemod_count(void)
{
	return count;
}

const struct pemod *pemod_at(int i)
{
	return (i >= 0 && i < count) ? &mods[i] : NULL;
}

int pemod_find(const char *name)
{
	char want[PEMOD_NAME_MAX + 1];
	if (!name || !name[0])
		return -1;
	name_set(want, name);
	for (int i = 0; i < count; i++) {
		if (!mods[i].used)
			continue;
		size_t k = 0;
		while (mods[i].name[k] && mods[i].name[k] == want[k])
			k++;
		if (mods[i].name[k] == '\0' && want[k] == '\0')
			return i;
	}
	return -1;
}

bool pemod_add(const char *name, const uint8_t *image, size_t size, uint64_t base)
{
	if (!name || !name[0] || !image || size == 0) {
		why_set("a module needs a name and an image");
		return false;
	}
	if (count >= PEMOD_MAX) {
		why_set("the module table is full");
		return false;
	}
	if (pemod_find(name) >= 0) {
		why_set("that module is already loaded");
		return false;
	}
	struct pemod *m = &mods[count];
	memset(m, 0, sizeof(*m));
	enum pe_err e = pe_parse(&m->pe, image, size);
	if (e != PE_OK) {
		why_set(pe_err_str(e));
		return false;
	}
	name_set(m->name, name);
	m->image = image;
	m->size = size;
	m->base = base;
	m->used = true;
	count++;
	return true;
}

/* A 32-bit field of the image, by RVA. 0 when it is not backed by file bytes. */
static uint32_t rv32(const struct pe_image *img, uint32_t rva)
{
	uint32_t off = pe_rva_to_off(img, rva, 4);
	if (off == PE_OFF_NONE)
		return 0;
	const uint8_t *p = img->data + off;
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static uint16_t rv16(const struct pe_image *img, uint32_t rva)
{
	uint32_t off = pe_rva_to_off(img, rva, 2);
	if (off == PE_OFF_NONE)
		return 0;
	const uint8_t *p = img->data + off;
	return (uint16_t)(p[0] | (p[1] << 8));
}

/* The address of `func` in module `mod`, or 0. Forwarders are followed. */
static uint64_t export_in(int mod, const char *func, unsigned depth)
{
	if (mod < 0 || mod >= count || !mods[mod].used || !func || !func[0])
		return 0;
	if (depth > PEMOD_FORWARD_MAX) {
		why_set("a forwarder chain is too long (or loops)");
		return 0;
	}
	const struct pemod *m = &mods[mod];
	uint32_t dir = m->pe.dir_rva[0];
	uint32_t dsz = m->pe.dir_size[0];
	if (dir == 0 || dsz == 0) {
		why_set("that module has no export table");
		return 0;
	}
	uint32_t names = rv32(&m->pe, dir + 32);       /* AddressOfNames */
	uint32_t funcs = rv32(&m->pe, dir + 28);       /* AddressOfFunctions */
	uint32_t ords = rv32(&m->pe, dir + 36);        /* AddressOfNameOrdinals */
	uint32_t n = rv32(&m->pe, dir + 24);           /* NumberOfNames */
	if (names == 0 || funcs == 0 || ords == 0 || n == 0 || n > 65536) {
		why_set("that module's export table is not usable");
		return 0;
	}
	size_t flen = 0;
	while (func[flen] && flen < 256)
		flen++;
	for (uint32_t i = 0; i < n; i++) {
		uint32_t name_rva = rv32(&m->pe, names + i * 4);
		uint32_t off = pe_rva_to_off(&m->pe, name_rva, (uint32_t)flen + 1);
		if (off == PE_OFF_NONE)
			continue;
		const char *cand = (const char *)(m->pe.data + off);
		size_t k = 0;
		while (k < flen && cand[k] == func[k])
			k++;
		if (k != flen || cand[k] != '\0')
			continue;
		uint16_t ord = rv16(&m->pe, ords + i * 2);
		uint32_t fn_rva = rv32(&m->pe, funcs + (uint32_t)ord * 4);
		if (fn_rva == 0) {
			why_set("that export has no address");
			return 0;
		}
		/* an address inside the export directory is not code: it is a forwarder string */
		if (fn_rva >= dir && fn_rva < dir + dsz) {
			uint32_t foff = pe_rva_to_off(&m->pe, fn_rva, 1);
			if (foff == PE_OFF_NONE) {
				why_set("a forwarder points nowhere");
				return 0;
			}
			const char *fw = (const char *)(m->pe.data + foff);
			char target[PEMOD_NAME_MAX + 1];
			size_t t = 0;
			while (fw[t] && fw[t] != '.' && t < PEMOD_NAME_MAX) {
				target[t] = fw[t];
				t++;
			}
			target[t] = '\0';
			if (fw[t] != '.' || !target[0]) {
				why_set("a forwarder is not of the form LIBRARY.Function");
				return 0;
			}
			int next = pemod_find(target);
			if (next < 0) {
				why_set("a forwarder names a module that is not loaded");
				return 0;
			}
			return export_in(next, fw + t + 1, depth + 1);
		}
		return m->base + fn_rva;
	}
	why_set("no such export");
	return 0;
}

uint64_t pemod_export(int mod, const char *func)
{
	why[0] = '\0';
	return export_in(mod, func, 0);
}
