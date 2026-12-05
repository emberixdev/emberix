/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "personality.h"
#include "ntver.h"

static const struct personality list[PERSONALITY_COUNT] = {
	{ "win32", "Win32 on Windows 11 24H2", "11",
	  "the default: the newest NT, and every export the DLL layer knows" },
	{ "win32-7", "Win32 on Windows 7 SP1", "7",
	  "a 2009 desktop: a call that arrived later is refused by name" },
	{ "winxp", "Win32 on Windows XP", "xp",
	  "an old desktop: a Vista-era call is refused by name" },
};

/* When an export arrived. Documented history, and only for exports this system has: a call that
 * is not here is allowed, because the gate refuses what it knows and never invents a refusal. */
struct export_age {
	const char *dll;
	const char *proc;
	const char *since;
	uint32_t major, minor;
};

static const struct export_age ages[] = {
	{ "kernel32.dll", "GetTickCount64", "Windows Vista", 6, 0 },
	{ "kernel32.dll", "GetFileSizeEx", "Windows 2000", 5, 0 },
	{ "kernel32.dll", "SetFilePointerEx", "Windows 2000", 5, 0 },
	{ "kernel32.dll", "MoveFileExW", "Windows NT 4.0", 4, 0 },
	{ "kernel32.dll", "GetModuleFileNameW", "Windows NT 3.1", 3, 1 },
};

#define AGE_COUNT (sizeof(ages) / sizeof(ages[0]))

static unsigned current;

static bool same(const char *a, const char *b)
{
	if (!a || !b)
		return false;
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

const struct personality *personality_all(void)
{
	return list;
}

unsigned personality_count(void)
{
	return PERSONALITY_COUNT;
}

unsigned personality_index(void)
{
	return current;
}

const struct personality *personality_current(void)
{
	return &list[current];
}

int personality_find(const char *name)
{
	if (!name || !name[0])
		return -1;
	for (unsigned i = 0; i < PERSONALITY_COUNT; i++)
		if (same(list[i].name, name))
			return (int)i;
	return -1;
}

bool personality_select(unsigned index)
{
	if (index >= PERSONALITY_COUNT)
		return false;
	if (!ntv_select_name(list[index].nt))
		return false;         /* the table and ntver.h disagree: a build fault */
	current = index;
	return true;
}

bool personality_select_name(const char *name)
{
	int i = personality_find(name);
	return i >= 0 && personality_select((unsigned)i);
}

static const struct export_age *age_of(const char *dll, const char *proc)
{
	if (!dll || !proc)
		return NULL;
	for (unsigned i = 0; i < AGE_COUNT; i++)
		if (same(ages[i].dll, dll) && same(ages[i].proc, proc))
			return &ages[i];
	return NULL;
}

bool personality_allows(const char *dll, const char *proc)
{
	const struct export_age *a = age_of(dll, proc);
	if (!a)
		return true;
	return ntv_at_least(a->major, a->minor);
}

const char *personality_introduced(const char *dll, const char *proc)
{
	const struct export_age *a = age_of(dll, proc);
	return a ? a->since : NULL;
}
