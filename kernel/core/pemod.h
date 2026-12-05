/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The module table: every PE image this system has mapped, and how to find an export in one.
 *
 * A Windows program does not call a function by address; it names a library and a function, and
 * the loader has to turn that name into an address in the program's own space. That is what this
 * table is for. It holds the name, where the image sits, and enough of the parsed headers to walk
 * the export directory - including the forwarders, where a "function" in one library is really a
 * string naming another library's function, which is how kernel32 hands most of its work to
 * ntdll on real Windows.
 */
#ifndef CORE_PEMOD_H
#define CORE_PEMOD_H

#include <emberix/types.h>
#include "pe.h"

#define PEMOD_MAX      24
#define PEMOD_NAME_MAX 48

struct pemod {
	bool used;
	char name[PEMOD_NAME_MAX + 1];  /* "kernel32.dll", folded to lower case */
	uint64_t base;                  /* where the image sits in the target space */
	const uint8_t *image;           /* the bytes it was parsed from */
	size_t size;
	struct pe_image pe;
};

void pemod_reset(void);
/* Add a module. False when the table is full, the image does not parse, or the name is taken. */
bool pemod_add(const char *name, const uint8_t *image, size_t size, uint64_t base);
int pemod_count(void);
const struct pemod *pemod_at(int i);
/* Case-insensitive; "kernel32" and "KERNEL32.DLL" find the same module. -1 when absent. */
int pemod_find(const char *name);
/* An export's address, following forwarders (up to eight hops). 0 when there is none. */
uint64_t pemod_export(int mod, const char *func);
/* Set the reason a call from outside this file failed, so a load reports one story. */
void pemod_why_set(const char *s);
/* Why the last call failed, for a log line. Never NULL, may be empty. */
const char *pemod_why(void);

#endif
