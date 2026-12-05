/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The system DLL registry: which libraries exist, and what a name in one resolves to.
 *
 * A Windows program asks for a library by name ("KERNEL32.dll", "kernel32", a path with the
 * name at the end) and then asks it for an export ("CreateFileW"). Emberix answers both
 * questions here, without any file on disk: a system DLL is a Cinder module compiled into the
 * kernel image (core/lua/dll/<name>.lua -> FLXM by tools/apimapc.py -> one table by
 * tools/dlltable.py), and its exports are the map entries the API-map engine already
 * validates and resolves.
 *
 * Three answers are distinct, and the difference is what the app sees:
 *   the module is not a system DLL          STATUS_DLL_NOT_FOUND / ERROR_MOD_NOT_FOUND (126)
 *   the module is there, the export is not  ERROR_PROC_NOT_FOUND (127)
 *   the export is there, the call is denied SPARK_E_PROHIBITED, from the map itself
 *
 * A missing library is never stood in for. The app asked for a library this system does not
 * have, and the honest answer is the error Windows would give it.
 *
 * The module tables are shared, immutable and loaded once. Anything a DLL would keep per
 * process lives in struct app_state, owned by the Cup: two programs that load kernel32.dll
 * share every instruction of it and none of their last-error values.
 */
#ifndef CORE_DLL_H
#define CORE_DLL_H
#include <emberix/types.h>
#include "../route/apimap.h"

#define DLL_NAME_MAX     32
#define DLL_MAX_MODULES  16
#define DLL_REF_MAX      0xFFFFu

/* Windows' own numbers, the ones an app compares GetLastError() against. */
#define DLL_WIN_FILE_NOT_FOUND  2u
#define DLL_WIN_MOD_NOT_FOUND   126u
#define DLL_WIN_PROC_NOT_FOUND  127u
#define DLL_WIN_BAD_EXE_FORMAT  193u

enum dll_status {
	DLL_OK = 0,
	DLL_E_NOT_FOUND,       /* not a system library this personality has */
	DLL_E_PROC_NOT_FOUND,  /* the library is there, the export is not */
	DLL_E_BAD_NAME,        /* empty, too long, or not a plain library name */
	DLL_E_BAD_IMAGE,       /* a module table failed validation: a build fault */
	DLL_E_TOO_MANY,        /* registry full, or a module's reference count wrapped */
};

const char *dll_status_name(enum dll_status s);
uint32_t dll_status_error(enum dll_status s);

/* One compiled system DLL. name is canonical: lower case, ending in ".dll". */
struct dll_module {
	char name[DLL_NAME_MAX];
	struct apimap api;
	uint16_t id;
	uint16_t refs;
};

/* One row of the generated table (build/gen/dll_builtin.c). */
struct dll_builtin {
	const char *name;
	const uint8_t *blob;
	uint32_t size;
};

struct dll_registry {
	struct dll_module mod[DLL_MAX_MODULES];
	unsigned count;
	const char *why;            /* set when the registry refused to load */
	char failed[DLL_NAME_MAX];  /* the module that made it refuse */
};

/*
 * Canonicalise a library name the way Windows matches one: take the base name (after the last
 * separator), fold ASCII case, and add ".dll" when there is no extension. Returns false for a
 * name that cannot be a library name (empty, too long, or containing spaces or wildcards).
 */
bool dll_canon(const char *name, size_t len, char *out, size_t cap);

/* Load and validate every module in the generated table. Returns true, or false with why set. */
bool dll_registry_init(struct dll_registry *r, const struct dll_builtin *set, unsigned n);

/* Find a module without taking a reference. */
struct dll_module *dll_find(const struct dll_registry *r, const char *name, size_t len);

/* Load (find, then one more reference). NULL with *st set when it is not a system library. */
struct dll_module *dll_load(struct dll_registry *r, const char *name, size_t len,
                            enum dll_status *st);
void dll_unload(struct dll_module *m);

/*
 * One import, the way a loader asks for it: library, then export. On DLL_OK, *out holds the
 * map's answer (route / synthesize / deny) and *out_mod the module.
 */
enum dll_status dll_resolve(struct dll_registry *r, const char *mod, size_t mod_len,
                            const char *proc, size_t proc_len, struct apimap_result *out,
                            struct dll_module **out_mod);

unsigned dll_export_count(const struct dll_module *m);

/* Per-program state: the last error is the program's, not the library's. */
struct app_state {
	uint32_t cup_id;
	int32_t last_error;
};

void app_state_init(struct app_state *a, uint32_t cup_id);
void app_set_last_error(struct app_state *a, int32_t e);
int32_t app_last_error(const struct app_state *a);

/* The one registry the system has: loaded once at boot, shared by every program. */
struct dll_registry *dll_global_init(void);   /* NULL when the table does not validate */
struct dll_registry *dll_global(void);        /* NULL before dll_global_init() */

/* The table the kernel image was built with. */
extern const struct dll_builtin dll_builtin[];
extern const unsigned dll_builtin_count;

#endif
