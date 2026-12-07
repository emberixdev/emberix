/* SPDX-License-Identifier: Apache-2.0 */
/* The profile list: names that are usable, no duplicates, and a chooser that cannot pick what is
 * not there. The logon has no password by design, so what it must get right is being honest about
 * what it is: a list of names and a selection. */
#include "harness.h"
#include "../kernel/core/profile.h"
#include <string.h>

static void test_list(void)
{
	CHECK(eb_profile_count() >= 1);
	CHECK(eb_profile_count() <= EB_PROFILE_MAX);
	for (unsigned i = 0; i < eb_profile_count(); i++) {
		const struct eb_profile *p = eb_profile_at(i);
		CHECK(p != NULL);
		CHECK(eb_profile_valid_name(p->name));
		CHECK(eb_profile_find(p->name) == (int)i);
		for (unsigned j = i + 1; j < eb_profile_count(); j++)
			CHECK(eb_profile_find(eb_profile_at(j)->name) != (int)i);
	}
	CHECK(eb_profile_at(eb_profile_count()) == NULL);
}

static void test_names(void)
{
	CHECK(!eb_profile_valid_name(NULL));
	CHECK(!eb_profile_valid_name(""));
	char big[EB_PROFILE_NAME_MAX + 4];
	memset(big, 'a', sizeof big - 1);
	big[sizeof big - 1] = 0;
	CHECK(!eb_profile_valid_name(big));
	big[EB_PROFILE_NAME_MAX - 1] = 0;
	CHECK(eb_profile_valid_name(big));
	CHECK(!eb_profile_valid_name("bad\tname"));
	CHECK(!eb_profile_valid_name("bad\nname"));
	CHECK(eb_profile_find("") == -1);
	CHECK(eb_profile_find("No Such Profile") == -1);
}

static void test_choose(void)
{
	CHECK(eb_profile_choose(0));
	CHECK(eb_profile_current() == 0);
	CHECK(!eb_profile_choose(eb_profile_count()));
	CHECK(eb_profile_current() == 0);
	CHECK(!eb_profile_choose(4000000000u));
	if (eb_profile_count() > 1) {
		CHECK(eb_profile_choose(1));
		CHECK(eb_profile_current() == 1);
	}
	CHECK(eb_profile_choose(0));
}

int main(void)
{
	test_list();
	test_names();
	test_choose();
	TEST_DONE();
}
