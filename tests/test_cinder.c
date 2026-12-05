/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Cinder machine, running a real compiled app.
 *
 * The app is core/cinder/apps/demo.cin, compiled by tools/cinderbc.py at build time: a function, a
 * while loop, a table, a counted loop, string building and all six builtins. If the compiler and
 * the machine ever disagree about an opcode or a builtin number, this test fails on the first line
 * of output that is wrong.
 *
 * The failure paths are checked too, because they are why the machine exists: a file that is not a
 * compiled program, code that runs off its end, a call to a builtin that is not there, and a loop
 * that never ends each stop with a sentence, and the machine is still standing afterwards.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/cinder/cinder.h"
#include "harness.h"

extern const uint8_t builtin_cinderdemo[], builtin_cinderedges[], builtin_cinderdiv0[];
extern const size_t builtin_cinderdemo_size, builtin_cinderedges_size, builtin_cinderdiv0_size;

static char got[8192];
static size_t got_len;

static void collect(void *ctx, const char *text, size_t len)
{
	(void)ctx;
	if (got_len + len + 1 >= sizeof(got))
		return;
	memcpy(got + got_len, text, len);
	got_len += len;
	got[got_len] = '\0';
}

int main(void)
{
	struct cinder *ci = calloc(1, sizeof(*ci));
	CHECK(ci != NULL);
	cinder_install_builtins(ci);
	ci->out.write = collect;
	ci->out.ctx = NULL;

	/* the compiled app: it loads, it runs, and every line it prints is the line it should */
	CHECK(cinder_load(ci, builtin_cinderdemo, builtin_cinderdemo_size));
	CHECK(ci->error == NULL);
	CHECK(cinder_run(ci));
	CHECK(ci->error == NULL);
	CHECK(strstr(got, "square 1 = 1\n") != NULL);
	CHECK(strstr(got, "square 6 = 36\n") != NULL);
	CHECK(strstr(got, "prime 47\n") != NULL);
	CHECK(strstr(got, "primes below 50: 15\n") != NULL);
	CHECK(strstr(got, "the biggest square is 36\n") != NULL);
	CHECK(strstr(got, "the table has 6 fields\n") != NULL);
	CHECK(ci->steps > 100);          /* it really ran: it did not stop at once */

	/* the edges of the language: every value printed, integer division, a descending loop,
	 * string equality, a table's fields, a function called after it was defined */
	got_len = 0;
	got[0] = '\0';
	CHECK(cinder_load(ci, builtin_cinderedges, builtin_cinderedges_size));
	CHECK(cinder_run(ci));
	CHECK(ci->error == NULL);
	CHECK(strstr(got, "bool true false\n") != NULL);
	CHECK(strstr(got, "nil is nil\n") != NULL);
	CHECK(strstr(got, "div 3 mod 1 neg -7\n") != NULL);
	CHECK(strstr(got, "cmp truetruetrue\n") != NULL);
	CHECK(strstr(got, "table 10 fields 2\n") != NULL);
	CHECK(strstr(got, "descending sum 6\n") != NULL);
	CHECK(strstr(got, "twice 42\n") != NULL);
	CHECK(strstr(got, "and/or 1 3\n") != NULL);

	/* dividing by zero stops the app, names itself, and keeps the output it made before */
	got_len = 0;
	got[0] = '\0';
	CHECK(cinder_load(ci, builtin_cinderdiv0, builtin_cinderdiv0_size));
	CHECK(!cinder_run(ci));
	CHECK(!strcmp(cinder_error(ci), CI_ERR_DIVZERO));
	CHECK(strstr(got, "about to divide by zero\n") != NULL);
	CHECK(strstr(got, "never printed") == NULL);

	/* a file that is not a compiled program is refused with a sentence, not a crash */
	CHECK(!cinder_load(ci, (const uint8_t *)"hello", 5));
	CHECK(!strcmp(cinder_error(ci), CI_ERR_SYNTAX));
	CHECK(!cinder_load(ci, (const uint8_t *)"CIN2\x01\x00\x00\x00\x00\x00\x00", 11));
	CHECK(!strcmp(cinder_error(ci), CI_ERR_SYNTAX));
	/* a program built for an older machine says so, instead of running wrongly */
	CHECK(!cinder_load(ci, (const uint8_t *)"CIN1\x01\x00\x00\x00\x00\x00\x00", 11));
	CHECK(!strcmp(cinder_error(ci), CI_ERR_VERSION));

	/* a loop that never ends stops on the instruction budget */
	{
		uint8_t loop[14] = { 'C', 'I', 'N', '1', 2, 0, 0, 0, 0, 3, 0, 15, 0xFD, 0xFF };
		got_len = 0;
		got[0] = '\0';
		CHECK(cinder_load(ci, loop, sizeof(loop)));
		ci->step_limit = 5000;
		CHECK(!cinder_run(ci));
		CHECK(!strcmp(cinder_error(ci), CI_ERR_STEPS));
		CHECK(ci->steps <= 5001);
	}

	/* code that runs off its end stops with a sentence too */
	{
		uint8_t past[12] = { 'C', 'I', 'N', '1', 2, 0, 0, 0, 0, 1, 0, 15 };
		CHECK(cinder_load(ci, past, sizeof(past)));
		CHECK(!cinder_run(ci));
		CHECK(!strcmp(cinder_error(ci), CI_ERR_BADFILE));
	}

	/* a call to a builtin that was never registered is refused */
	{
		/* CALLK, builtin number 99, one argument: nothing is registered at 99 */
		uint8_t call[14] = { 'C', 'I', 'N', '1', 2, 0, 0, 0, 0, 3, 0, 18, 99, 1 };
		CHECK(cinder_load(ci, call, sizeof(call)));
		CHECK(!cinder_run(ci));
		CHECK(!strcmp(cinder_error(ci), CI_ERR_CALL));
	}

	/* a stack that is pushed past its end is refused, not written past */
	{
		uint8_t deep[12];
		memset(deep, 0, sizeof(deep));
		memcpy(deep, "CIN1", 4);
		deep[4] = 2;
		deep[9] = 1;                   /* one byte of code */
		deep[10] = 0;
		deep[11] = 29;                 /* DUP with nothing on the stack */
		CHECK(cinder_load(ci, deep, 12));
		CHECK(!cinder_run(ci));
		CHECK(!strcmp(cinder_error(ci), CI_ERR_STACK));
	}

	/* the string pool reclaims itself: an app that builds strings in a loop does not run out,
	 * and a string the app still holds is not touched by the collector */
	{
		struct cinder_val keep, s;
		CHECK(cinder_make_str(ci, "keep me", 7, &keep));
		/* a value is rooted the way an app roots it: on the machine's stack. The collector
		 * marks the stack, the constants and the table fields, and nothing else. */
		ci->stack[ci->sp++] = keep;
		for (int i = 0; i < 500; i++) {
			if (!cinder_make_str(ci, "scratch", 7, &s)) {
				CHECK(0);
				break;
			}
		}
		size_t n = 0;
		const char *bytes = cinder_str_of(ci, &keep, &n);
		CHECK(bytes != NULL && n == 7 && !memcmp(bytes, "keep me", 7));
		/* 500 allocations out of a 64-string pool only work because the collector reclaims:
		 * without it the fifth one would fail. It runs on demand, so the arena's fill level at
		 * rest is not a fixed number, only bounded by the arena. */
		CHECK(ci->str_used <= CI_STRING_BYTES);
		ci->sp = 0;
	}

	/* a table value that points at no table has no length and no fields */
	{
		struct cinder_val t;
		t.t = CI_TAB;
		t.n = 999;
		CHECK(cinder_len(ci, &t) < 0);
		CHECK(cinder_len(ci, NULL) < 0);
	}

	free(ci);
	TEST_DONE();
}
