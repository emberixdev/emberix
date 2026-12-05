/* SPDX-License-Identifier: Apache-2.0 */
/* This file feeds deliberately malformed formats to the engine. */
#pragma GCC diagnostic ignored "-Wformat"
#pragma GCC diagnostic ignored "-Wformat-extra-args"
#pragma GCC diagnostic ignored "-Wformat-overflow"
#pragma GCC diagnostic ignored "-Wformat-security"
#pragma GCC diagnostic ignored "-Wformat-zero-length"
#include <string.h>
#include <kernel.h>
#include "harness.h"

static char buf[256];
#define F(...) (ksnprintf(buf, sizeof buf, __VA_ARGS__), buf)

int main(void)
{
	CHECK_STR(F("plain"), "plain");
	CHECK_STR(F("%d %i", -42, 7), "-42 7");
	CHECK_STR(F("%u", 4294967295u), "4294967295");
	CHECK_STR(F("%x %X %#x %#X", 255, 255, 255, 255), "ff FF 0xff 0XFF");
	CHECK_STR(F("%o %#o", 8, 8), "10 010");
	CHECK_STR(F("%llx", 0xDEADBEEFCAFEF00DULL), "deadbeefcafef00d");
	CHECK_STR(F("%lu", 18446744073709551615UL), "18446744073709551615");
	CHECK_STR(F("%lld", (-9223372036854775807LL - 1)), "-9223372036854775808");
	CHECK_STR(F("%zu", (size_t)123), "123");
	CHECK_STR(F("%016llx", 0x1000ULL), "0000000000001000");
	CHECK_STR(F("[%5d]", 42), "[   42]");
	CHECK_STR(F("[%-5d]", 42), "[42   ]");
	CHECK_STR(F("[%05d]", -42), "[-0042]");
	CHECK_STR(F("[%+d]", 5), "[+5]");
	CHECK_STR(F("[%.3d]", 7), "[007]");
	CHECK_STR(F("[%.0d]", 0), "[]");
	CHECK_STR(F("[%s]", "hi"), "[hi]");
	CHECK_STR(F("[%8s]", "hi"), "[      hi]");
	CHECK_STR(F("[%-8s]", "hi"), "[hi      ]");
	CHECK_STR(F("[%.2s]", "hello"), "[he]");
	CHECK_STR(F("[%.4s]", "abcdefgh"), "[abcd]");
	CHECK_STR(F("[%s]", (char *)0), "[(null)]");
	CHECK_STR(F("[%c]", 'x'), "[x]");
	CHECK_STR(F("[%*d]", 6, 42), "[    42]");
	CHECK_STR(F("[%*d]", -6, 42), "[42    ]");
	CHECK_STR(F("100%%"), "100%");
	CHECK_STR(F("%p", (void *)0x1234), "0x1234");
	CHECK_STR(F("%p", (void *)0), "(nil)");
	CHECK_STR(F("%.4s|", "ACPIXXXX"), "ACPI|");
	CHECK_STR(F("%q"), "%q");          /* unknown conversion is echoed, not crashed on */
	CHECK_STR(F("dangling %"), "dangling ");

	/* Truncation: always NUL terminated, return value is the full length. */
	char small[8];
	int n = ksnprintf(small, sizeof small, "%s", "0123456789");
	CHECK(n == 10);
	CHECK_STR(small, "0123456");
	n = ksnprintf(small, 1, "abc");
	CHECK(n == 3 && small[0] == 0);
	CHECK(ksnprintf(NULL, 0, "abc") == 3);
	TEST_DONE();
}
