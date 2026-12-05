/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Which Windows this personality says it is.
 *
 * A program asks the system for its version and changes what it does: which API it calls,
 * which manifest it expects, whether it thinks a feature exists. Emberix answers from this
 * table, and the table is selectable, so the same program can run as if it were on Windows 7
 * or on the newest NT. The answer is one setting, read by every path that reports a version
 * (GetVersion, GetVersionEx, RtlGetVersion, the shell's `ver`).
 *
 * The numbers are recorded constants, not a claim about what is shipping today: they are the
 * release builds of the versions listed, and the newest entry is the default because that is
 * the one the user asked to target.
 */
#ifndef CORE_NTVER_H
#define CORE_NTVER_H

#include <emberix/types.h>

#define NTV_COUNT 6
#define NTV_PLATFORM_NT 2

struct nt_version {
	const char *name;        /* "Windows 11 24H2" */
	const char *short_name;  /* "11" — what the shell accepts */
	uint32_t major;
	uint32_t minor;
	uint32_t build;
	const char *csd;         /* service pack text, "" when none */
};

const struct nt_version *ntv_all(void);
unsigned ntv_count(void);
unsigned ntv_current_index(void);
const struct nt_version *ntv_current(void);

/* Pick by index or by short name ("11", "10", "8.1", "7", "vista"). */
bool ntv_select(unsigned index);
int ntv_find(const char *name);
bool ntv_select_name(const char *name);

/* The packed form GetVersion returns: build << 16 | minor << 8 | major. */
uint32_t ntv_packed(void);
/* True when the selected version is at least major.minor. */
bool ntv_at_least(uint32_t major, uint32_t minor);

#endif
