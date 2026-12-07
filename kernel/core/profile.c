/* SPDX-License-Identifier: Apache-2.0 */
#include "profile.h"

static const struct eb_profile profiles[] = {
	{ "Owner", 0, true },
	{ "Guest", 1, false },
};

static unsigned current;

unsigned eb_profile_count(void) { return (unsigned)(sizeof profiles / sizeof profiles[0]); }

const struct eb_profile *eb_profile_at(unsigned i)
{
	return i < eb_profile_count() ? &profiles[i] : NULL;
}

bool eb_profile_valid_name(const char *name)
{
	if (!name || !name[0])
		return false;
	unsigned n = 0;
	for (const char *p = name; *p; p++, n++) {
		if (n + 1 >= EB_PROFILE_NAME_MAX)
			return false;
		if ((unsigned char)*p < 0x20 || (unsigned char)*p == 0x7F)
			return false;
	}
	return true;
}

int eb_profile_find(const char *name)
{
	if (!eb_profile_valid_name(name))
		return -1;
	for (unsigned i = 0; i < eb_profile_count(); i++) {
		const char *a = profiles[i].name;
		const char *b = name;
		while (*a && *a == *b) {
			a++;
			b++;
		}
		if (*a == 0 && *b == 0)
			return (int)i;
	}
	return -1;
}

unsigned eb_profile_current(void) { return current; }

bool eb_profile_choose(unsigned i)
{
	if (i >= eb_profile_count())
		return false;
	current = i;
	return true;
}
