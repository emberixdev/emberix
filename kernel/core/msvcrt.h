/* SPDX-License-Identifier: Apache-2.0 */
/*
 * msvcrt: the C runtime a 32-bit Windows program is linked against.
 *
 * The installer imports 24 names from MSVCRT.dll, and they are not one thing. Some are plumbing
 * that must run for the CRT to start, some are real work the kernel can do, and some cannot be
 * answered honestly at all yet. So each one carries a decision and a reason, the reasons are
 * printed at boot, and a name with no honest answer stays unbound instead of returning a
 * plausible zero - a stub that lies turns into a bug somewhere else, with no line pointing here.
 */
#ifndef EMBERIX_MSVCRT_H
#define EMBERIX_MSVCRT_H

#include <kernel.h>

/* The selector range these entries live in. The gate's own table is numbered from 1, and
 * BINDING_COUNT + 1 is already the DispatchMessageW lookup, so a runtime's entries get their own
 * range rather than a number that means two things depending on who reads it. */
#define MSVCRT_SEL_BASE 0x100u

/* 1-based index of a bound name, or 0 when the name is not bound here (including the names this
 * module has decided not to bind). */
unsigned msvcrt_find(const char *name);
/* The entry at a 0-based index, bound or not: the table is the record, and it holds both. */
unsigned msvcrt_count(void);
const char *msvcrt_name(unsigned i);
const char *msvcrt_decision(unsigned i);
uint64_t (*msvcrt_fn(unsigned i))(void);
unsigned msvcrt_bound_count(void);
/* The two values the runtime keeps for a program: what it said it was, and its math-error
 * handler. Both are recorded rather than acted on, and both can be asked for. */
uint64_t msvcrt_app_type(void);
uint64_t msvcrt_math_error_handler(void);
/* The whole table and its decisions, one line per name, for a boot log that says what is served
 * and what is not. */
void msvcrt_print_decisions(void);

/* Two rules the gate owns and this module borrows rather than reimplements: a program's address
 * is a number translated through that Cup's tables, never followed. */
bool w32_user_copy_in(void *dst, uint64_t va, size_t n);
bool w32_user_copy_out(uint64_t va, const void *src, size_t n);
/* End the program from inside a call, the way ExitProcess does. */
uint64_t w32_end_program(uint64_t code);

#endif
