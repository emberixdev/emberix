/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The personality: which Windows this system is pretending to be, as one named choice.
 *
 * A version number alone is not a personality. A personality says which version a program is
 * told about, and the DLL layer answers to the same number: an export that did not exist yet on
 * that version is refused with ERROR_PROC_NOT_FOUND (127), the error Windows would have given,
 * instead of being quietly served by a newer system. That is the whole point of the switch - a
 * program written for Windows 7 that asks for a Windows 10 call is told the call is not there,
 * which is what makes it fall back to the path it has.
 *
 * The versions are the recorded release numbers in ntver.h. The introduction versions below are
 * documented history, not a claim about anything shipping today, and a call that is not in the
 * table is allowed: this gate refuses what it knows, and it never invents a refusal.
 */
#ifndef CORE_PERSONALITY_H
#define CORE_PERSONALITY_H

#include <emberix/types.h>

#define PERSONALITY_COUNT 3

struct personality {
	const char *name;      /* what the shell accepts: "win32", "win32-7", "winxp" */
	const char *label;     /* "Win32 on Windows 11 24H2" */
	const char *nt;        /* the ntver short name it reports: "11", "7", "xp" */
	const char *note;      /* one line: what this personality is for */
};

const struct personality *personality_all(void);
unsigned personality_count(void);
unsigned personality_index(void);
const struct personality *personality_current(void);

/* Pick by index or by name. Selecting one also selects the version it reports. */
int personality_find(const char *name);
bool personality_select(unsigned index);
bool personality_select_name(const char *name);

/*
 * False when this personality's DLL layer does not have that export, because the export arrived
 * in a later Windows than the one being reported. dll_resolve turns that into
 * ERROR_PROC_NOT_FOUND, the same answer a real system gives.
 */
bool personality_allows(const char *dll, const char *proc);

/* The version an export arrived in, for `resolve` to explain a refusal. NULL when unknown. */
const char *personality_introduced(const char *dll, const char *proc);

#endif
