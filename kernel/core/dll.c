/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "dll.h"
#include "personality.h"

static bool str_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

const char *dll_status_name(enum dll_status s)
{
	switch (s) {
	case DLL_OK: return "ok";
	case DLL_E_NOT_FOUND: return "no such library";
	case DLL_E_PROC_NOT_FOUND: return "no such export";
	case DLL_E_BAD_NAME: return "not a library name";
	case DLL_E_BAD_IMAGE: return "module table is invalid";
	case DLL_E_TOO_MANY: return "registry full or reference count exhausted";
	}
	return "?";
}

uint32_t dll_status_error(enum dll_status s)
{
	switch (s) {
	case DLL_OK: return 0;
	case DLL_E_PROC_NOT_FOUND: return DLL_WIN_PROC_NOT_FOUND;
	case DLL_E_BAD_IMAGE: return DLL_WIN_BAD_EXE_FORMAT;
	case DLL_E_NOT_FOUND:
	case DLL_E_BAD_NAME:
	case DLL_E_TOO_MANY:
		break;
	}
	/* A library that cannot be produced is, to the program, a library that is not there. */
	return DLL_WIN_MOD_NOT_FOUND;
}

bool dll_canon(const char *name, size_t len, char *out, size_t cap)
{
	if (!name || !out || cap == 0 || len == 0 || len > DLL_NAME_MAX * 2)
		return false;
	/* the base name: everything after the last separator, as Windows matches a path */
	size_t start = 0;
	for (size_t i = 0; i < len; i++)
		if (name[i] == '\\' || name[i] == '/')
			start = i + 1;
	size_t n = len - start;
	if (n == 0 || n >= DLL_NAME_MAX - 4 || n + 1 > cap)
		return false;
	bool dot = false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)name[start + i];
		/* no control characters, no spaces, no wildcards, nothing a path or a pattern needs */
		if (c <= 0x20 || c == 0x7f || c == '*' || c == '?' || c == ':' || c == '"' ||
		    c == '<' || c == '>' || c == '|' || c == ';' || c == ',')
			return false;
		if (c == '.')
			dot = true;
		out[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : (char)c;
	}
	if (!dot) {
		if (n + 5 > cap)
			return false;
		out[n++] = '.';
		out[n++] = 'd';
		out[n++] = 'l';
		out[n++] = 'l';
	}
	out[n] = '\0';
	return true;
}

/* "kernel32" agrees with "kernel32.dll": the same letters, then nothing or a dot. */
static bool module_name_matches(const struct apimap *api, const char *canon)
{
	size_t i = 0;
	while (api->name[i] && canon[i]) {
		char a = api->name[i];
		char b = canon[i];
		if (a >= 'A' && a <= 'Z')
			a = (char)(a + 32);
		if (a != b)
			return false;
		i++;
	}
	return api->name[i] == '\0' && (canon[i] == '\0' || canon[i] == '.');
}

bool dll_registry_init(struct dll_registry *r, const struct dll_builtin *set, unsigned n)
{
	if (!r)
		return false;
	memset(r, 0, sizeof(*r));
	r->why = NULL;
	if (!set || n == 0) {
		r->why = "the system DLL table is empty";
		return false;
	}
	if (n > DLL_MAX_MODULES) {
		r->why = "more system DLLs than the registry holds";
		return false;
	}
	for (unsigned i = 0; i < n; i++) {
		struct dll_module *m = &r->mod[i];
		size_t len = 0;
		if (!set[i].name || !set[i].blob || set[i].size == 0) {
			r->why = "a system DLL entry is empty";
			return false;
		}
		while (set[i].name[len])
			len++;
		if (!dll_canon(set[i].name, len, m->name, sizeof(m->name))) {
			r->why = "a system DLL has an unusable name";
			for (unsigned k = 0; k < sizeof(r->failed) - 1 && k < len; k++)
				r->failed[k] = set[i].name[k];
			return false;
		}
		enum apimap_err e = apimap_load(&m->api, set[i].blob, set[i].size);
		if (e != APIMAP_E_OK) {
			r->why = apimap_err_str(e);
			for (unsigned k = 0; k < sizeof(r->failed) - 1 && m->name[k]; k++)
				r->failed[k] = m->name[k];
			return false;
		}
		/*
		 * The module must call itself what the registry calls it, up to the extension:
		 * "kernel32" for "kernel32.dll". A table whose insides disagree with its filename
		 * would answer lookups under one name and report another in the log.
		 */
		if (!module_name_matches(&m->api, m->name)) {
			r->why = "a system DLL's module name does not match its file name";
			for (unsigned k = 0; k < sizeof(r->failed) - 1 && m->name[k]; k++)
				r->failed[k] = m->name[k];
			return false;
		}
		m->id = (uint16_t)i;
		m->refs = 0;
		r->count = i + 1;
	}
	return true;
}

struct dll_module *dll_find(const struct dll_registry *r, const char *name, size_t len)
{
	char canon[DLL_NAME_MAX];
	if (!r || !dll_canon(name, len, canon, sizeof(canon)))
		return NULL;
	for (unsigned i = 0; i < r->count; i++)
		if (str_eq(r->mod[i].name, canon))
			return (struct dll_module *)&r->mod[i];
	return NULL;
}

struct dll_module *dll_load(struct dll_registry *r, const char *name, size_t len,
                            enum dll_status *st)
{
	char canon[DLL_NAME_MAX];
	if (st)
		*st = DLL_OK;
	if (!r) {
		if (st)
			*st = DLL_E_NOT_FOUND;
		return NULL;
	}
	if (!dll_canon(name, len, canon, sizeof(canon))) {
		if (st)
			*st = DLL_E_BAD_NAME;
		return NULL;
	}
	for (unsigned i = 0; i < r->count; i++) {
		if (!str_eq(r->mod[i].name, canon))
			continue;
		if (r->mod[i].refs == DLL_REF_MAX) {
			if (st)
				*st = DLL_E_TOO_MANY;
			return NULL;
		}
		r->mod[i].refs++;
		return &r->mod[i];
	}
	if (st)
		*st = DLL_E_NOT_FOUND;
	return NULL;
}

void dll_unload(struct dll_module *m)
{
	if (m && m->refs > 0)
		m->refs--;
}

enum dll_status dll_resolve(struct dll_registry *r, const char *mod, size_t mod_len,
                            const char *proc, size_t proc_len, struct apimap_result *out,
                            struct dll_module **out_mod)
{
	if (out_mod)
		*out_mod = NULL;
	if (!r || !proc || proc_len == 0)
		return DLL_E_BAD_NAME;
	/*
	 * Finding an export does not take a reference: Windows' GetProcAddress does not either.
	 * LoadLibrary takes one, and that is dll_load.
	 */
	struct dll_module *m = dll_find(r, mod, mod_len);
	if (!m) {
		char canon[DLL_NAME_MAX];
		return dll_canon(mod, mod_len, canon, sizeof(canon)) ? DLL_E_NOT_FOUND
		                                                    : DLL_E_BAD_NAME;
	}
	if (!apimap_resolve(&m->api, proc, proc_len, out))
		return DLL_E_PROC_NOT_FOUND;
	/*
	 * The personality has the last word: an export that arrived in a later Windows than the one
	 * being reported is refused with the same error a real system gives, so a program written for
	 * an older Windows takes the path it has instead of calling something that was not there.
	 */
	{
		char pname[64];
		size_t n = proc_len < sizeof(pname) - 1 ? proc_len : sizeof(pname) - 1;
		memcpy(pname, proc, n);
		pname[n] = 0;
		if (!personality_allows(m->name, pname))
			return DLL_E_PROC_NOT_FOUND;
	}
	if (out_mod)
		*out_mod = m;
	return DLL_OK;
}

unsigned dll_export_count(const struct dll_module *m)
{
	return m ? m->api.calls : 0;
}

static struct dll_registry the_registry;
static bool the_registry_ready;

struct dll_registry *dll_global_init(void)
{
	if (!dll_registry_init(&the_registry, dll_builtin, dll_builtin_count))
		return NULL;
	the_registry_ready = true;
	return &the_registry;
}

struct dll_registry *dll_global(void)
{
	return the_registry_ready ? &the_registry : NULL;
}

void app_state_init(struct app_state *a, uint32_t cup_id)
{
	if (!a)
		return;
	a->cup_id = cup_id;
	a->last_error = 0;
}

void app_set_last_error(struct app_state *a, int32_t e)
{
	if (a)
		a->last_error = e;
}

int32_t app_last_error(const struct app_state *a)
{
	return a ? a->last_error : 0;
}
