/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Lua translator: a system DLL whose exports are written in Cinder (the Lua-shaped app
 * language), and the layer that makes a native call land in one.
 *
 * A module is a compiled .cin file. For each call the translator loads it into a Cinder machine,
 * gives it three builtins - export() (which function), arg(n) (argument n, already a Cinder value)
 * and ret(v) (the answer) - and runs it. On the way in an integer register becomes a number and a
 * string pointer becomes a string; on the way out a number becomes a register value and a string
 * is copied into the caller's buffer. The module describes itself: asked for "?", it returns
 * "Name:sig,Name:sig", and a signature such as "ii>i" or "s>S" says how to translate.
 *
 * A Cinder error (divide by zero, budget spent, a type error) is the call failing: the caller
 * gets 0, lt_failures() counts it and lt_last_error() says why. The machine has fixed pools and
 * an instruction budget, so a bad module cannot take the system down.
 *
 * Limits: a string argument is read through the pointer as given, so a ring-3 caller needs a
 * copy-in step first (not wired); at most 4 register arguments; a module is re-loaded per call.
 */
#ifndef CORE_LTRANS_H
#define CORE_LTRANS_H
#include <emberix/types.h>

#define LT_MODULES 4
#define LT_EXPORTS 12
#define LT_NAME 32

struct lt_export {
	char dll[LT_NAME];
	char name[LT_NAME];
	char sig[12];
	int module;
};

void lt_reset(void);
/* Register a compiled module under a DLL name ("luamath.dll"). Returns the exports found, or -1. */
int lt_register(const char *dll, const uint8_t *blob, size_t size);
unsigned lt_export_count(void);
const struct lt_export *lt_export_at(unsigned i);
/* The slot for dll!proc, or -1. The dll name is matched case-insensitively. */
int lt_find(const char *dll, const char *proc);
/* Call a slot with up to four register-sized arguments. Failure returns 0. */
uint64_t lt_call(int slot, const uint64_t *args, unsigned argc);
unsigned lt_calls(void);
unsigned lt_failures(void);
const char *lt_last_error(void);

#endif
