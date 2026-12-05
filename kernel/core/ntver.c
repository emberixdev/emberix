/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "ntver.h"

static const struct nt_version versions[NTV_COUNT] = {
	{ "Windows 11 24H2", "11", 10, 0, 26100, "" },
	{ "Windows 11 23H2", "11-23h2", 10, 0, 22631, "" },
	{ "Windows 10 22H2", "10", 10, 0, 19045, "" },
	{ "Windows 8.1", "8.1", 6, 3, 9600, "" },
	{ "Windows 7 SP1", "7", 6, 1, 7601, "Service Pack 1" },
	{ "Windows XP", "xp", 5, 1, 2600, "Service Pack 3" },
};

static unsigned current;

const struct nt_version *ntv_all(void)
{
	return versions;
}

unsigned ntv_count(void)
{
	return NTV_COUNT;
}

unsigned ntv_current_index(void)
{
	return current;
}

const struct nt_version *ntv_current(void)
{
	return &versions[current];
}

bool ntv_select(unsigned index)
{
	if (index >= NTV_COUNT)
		return false;
	current = index;
	return true;
}

static bool str_same(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

int ntv_find(const char *name)
{
	if (!name)
		return -1;
	for (unsigned i = 0; i < NTV_COUNT; i++)
		if (str_same(versions[i].short_name, name))
			return (int)i;
	return -1;
}

bool ntv_select_name(const char *name)
{
	int i = ntv_find(name);
	return i >= 0 && ntv_select((unsigned)i);
}

uint32_t ntv_packed(void)
{
	const struct nt_version *v = ntv_current();
	return (v->build << 16) | (v->minor << 8) | v->major;
}

bool ntv_at_least(uint32_t major, uint32_t minor)
{
	const struct nt_version *v = ntv_current();
	if (v->major != major)
		return v->major > major;
	return v->minor >= minor;
}
