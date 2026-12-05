/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The module table: names, the export lookup, and what happens when a name is not there.
 *
 * The image is the real test DLL the other loader tests use, so the addresses this checks are
 * the ones in a real export table rather than in a table built for the test.
 */
#include <string.h>
#include "../kernel/core/pemod.h"
#include "harness.h"

extern const uint8_t builtin_testdll[];
extern const size_t builtin_testdll_size;

int main(void)
{
	pemod_reset();
	CHECK(pemod_count() == 0);
	CHECK(pemod_find("testdll") < 0);
	CHECK(pemod_add("testdll.dll", builtin_testdll, builtin_testdll_size, 0x10000000ull));
	CHECK(pemod_count() == 1);

	/* a module is found by its name in any case, with or without the extension */
	CHECK(pemod_find("testdll") == 0);
	CHECK(pemod_find("TESTDLL.DLL") == 0);
	CHECK(pemod_find("TestDll.DlL") == 0);
	CHECK(pemod_find("kernel32") < 0);
	CHECK(pemod_find("") < 0);
	CHECK(pemod_find(NULL) < 0);
	/* the same module twice is refused, and says so */
	CHECK(!pemod_add("TESTDLL", builtin_testdll, builtin_testdll_size, 0));
	CHECK(strstr(pemod_why(), "already loaded") != NULL);
	CHECK(pemod_count() == 1);

	/* every export the DLL has, at its RVA on top of the base it was added at */
	CHECK(pemod_export(0, "test_entry") == 0x10000000ull + 0x1000);
	CHECK(pemod_export(0, "test_read") == 0x10000000ull + 0x1010);
	CHECK(pemod_export(0, "test_call_import") == 0x10000000ull + 0x1040);
	/* A forwarder is not an address in this image: it names another module's function, and the
	 * lookup follows it. One hops through a second forwarder first. */
	CHECK(pemod_export(0, "test_forward") == 0x10000000ull + 0x1000);
	CHECK(pemod_export(0, "test_forward_chain") == 0x10000000ull + 0x1000);
	/* one that names a module nobody loaded fails with a reason, not an address */
	CHECK(pemod_export(0, "test_forward_missing") == 0);
	CHECK(strstr(pemod_why(), "not loaded") != NULL);
	/* and one that is not LIBRARY.Function at all says so */
	CHECK(pemod_export(0, "test_forward_bad") == 0);
	CHECK(strstr(pemod_why(), "LIBRARY.Function") != NULL);
	/* and one it does not have fails with a reason rather than an address */
	CHECK(pemod_export(0, "not_here") == 0);
	CHECK(strstr(pemod_why(), "no such export") != NULL);
	CHECK(pemod_export(0, "") == 0);
	CHECK(pemod_export(-1, "test_entry") == 0);
	CHECK(pemod_export(9, "test_entry") == 0);
	CHECK(pemod_at(9) == NULL);
	CHECK(pemod_at(0) != NULL && pemod_at(0)->base == 0x10000000ull);

	/* an image that is not a PE is refused, and the table is unchanged */
	{
		static const uint8_t junk[64] = { 'M', 'Z', 0x90 };
		CHECK(!pemod_add("junk.dll", junk, sizeof junk, 0));
		CHECK(pemod_why()[0] != '\0');
		CHECK(pemod_count() == 1);
	}
	/* a module with no name, or no image, is refused */
	CHECK(!pemod_add("", builtin_testdll, builtin_testdll_size, 0));
	CHECK(!pemod_add("x.dll", NULL, 0, 0));

	/* the table fills up and refuses the next one rather than overwriting */
	pemod_reset();
	{
		char nm[16];
		int added = 0;
		for (int i = 0; i < PEMOD_MAX + 4; i++) {
			nm[0] = 'm';
			nm[1] = (char)('a' + (i % 26));
			nm[2] = (char)('a' + (i / 26));
			nm[3] = '\0';
			if (pemod_add(nm, builtin_testdll, builtin_testdll_size, 0x1000ull * (unsigned)i))
				added++;
		}
		CHECK(added == PEMOD_MAX);
		CHECK(pemod_count() == PEMOD_MAX);
		CHECK(strstr(pemod_why(), "full") != NULL);
	}
	TEST_DONE();
}
