/* SPDX-License-Identifier: Apache-2.0 */
/* The NT version the personality reports, and that changing it changes every answer. */
#include <stdio.h>
#include <string.h>
#include "../kernel/core/ntver.h"
#include "harness.h"

int main(void)
{
	const struct nt_version *v = ntv_current();
	/* the newest entry is the default: that is the version the user asked to target */
	CHECK(ntv_current_index() == 0);
	CHECK_STR(v->short_name, "11");
	CHECK(v->major == 10 && v->minor == 0 && v->build == 26100);

	CHECK(ntv_count() == NTV_COUNT);
	for (unsigned i = 0; i < ntv_count(); i++) {
		const struct nt_version *a = &ntv_all()[i];
		CHECK(a->name != NULL && a->short_name != NULL && a->csd != NULL);
		CHECK(a->major >= 5);
		/* newest first: a later entry never has a higher build */
		if (i > 0)
			CHECK(a->build < ntv_all()[i - 1].build);
	}

	/* packed the way GetVersion packs it */
	CHECK(ntv_packed() == ((26100u << 16) | (0u << 8) | 10u));

	/* selecting by name, and the answers following */
	CHECK(ntv_select_name("7"));
	CHECK_STR(ntv_current()->name, "Windows 7 SP1");
	CHECK(ntv_packed() == ((7601u << 16) | (1u << 8) | 6u));
	CHECK(ntv_at_least(6, 1));
	CHECK(!ntv_at_least(6, 2));
	CHECK(!ntv_at_least(10, 0));
	CHECK_STR(ntv_current()->csd, "Service Pack 1");

	CHECK(ntv_select_name("10"));
	CHECK(ntv_current()->build == 19045);
	CHECK(ntv_at_least(10, 0));
	CHECK(!ntv_at_least(11, 0));

	CHECK(ntv_select_name("11-23h2"));
	CHECK(ntv_current()->build == 22631);

	CHECK(!ntv_select_name("3.11"));
	CHECK(!ntv_select_name(""));
	CHECK(ntv_find(NULL) < 0);
	CHECK(ntv_current()->build == 22631);           /* a refused change changes nothing */

	CHECK(ntv_select(4));
	CHECK(ntv_current_index() == 4);
	CHECK(!ntv_select(NTV_COUNT));
	CHECK(ntv_current_index() == 4);

	/* back to the default for anything that runs later */
	CHECK(ntv_select(0));
	TEST_DONE();
}
