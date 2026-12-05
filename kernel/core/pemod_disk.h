/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Loading a module from the file system into an address space: where to look for it, reading it,
 * mapping it, and registering it so another module's imports can find it.
 *
 * The search order is Windows': the program's own directory first, then the system directory.
 * That order is the one that matters most for Firefox, which ships nine DLLs beside its EXE and
 * must get its own nspr4.dll rather than someone else's.
 */
#ifndef CORE_PEMOD_DISK_H
#define CORE_PEMOD_DISK_H

#include <emberix/types.h>
#include "dll.h"
#include "pe_load.h"
#include "pemod.h"

/* Where the system's own libraries live: this system's system32. */
#define PEMOD_SYS_DIR   "/System/Libraries"
#define PEMOD_PATH_MAX  96
#define PEMOD_IMAGE_MAX (4 * MIB)   /* a module larger than this is refused by name */

/* The path a module would be loaded from, the program's directory first. False when it is
 * nowhere. */
bool pemod_locate(const char *name, const char *app_dir, char *path, size_t cap);

/* Map a module from disk into `space` and register it. `reg` is the native library registry, used
 * for imports no loaded PE module provides. Returns the module index, or -1 with the reason in
 * pemod_why(). `out` may be NULL. */
int pemod_load(struct vmm_space *space, struct dll_registry *reg, const char *name,
	       const char *app_dir, bool user, struct pe_loaded *out);

/* Forget every module and free the copies of their images. */
void pemod_disk_reset(void);

#endif
