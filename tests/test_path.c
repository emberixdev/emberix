/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <stdlib.h>
#include <kernel.h>
#include "../kernel/route/path.h"
#include "harness.h"

static const char *norm(const char *in, bool bs, enum path_err *e)
{
	static char out[PATH_MAX_LEN + 1];
	size_t n;
	*e = path_normalize(in, strlen(in), bs, out, sizeof(out), &n);
	if (*e == PATH_OK) CHECK(n == strlen(out));
	return out;
}

int main(void)
{
	enum path_err e;
	CHECK_STR(norm("/Home/Sam/Documents/a.txt", false, &e), "Home/Sam/Documents/a.txt"); CHECK(e == PATH_OK);
	CHECK_STR(norm("C:\\Users\\Sam\\a.txt", true, &e), "C:/Users/Sam/a.txt");
	CHECK_STR(norm("C:\\Users\\Sam\\a.txt", false, &e), "C:\\Users\\Sam\\a.txt");   /* '\' is just a letter outside Windows shapes */
	CHECK_STR(norm("//a///b//", false, &e), "a/b");
	CHECK_STR(norm("/a/./b/../c", false, &e), "a/c");
	CHECK_STR(norm("/a/b/..", false, &e), "a");
	CHECK_STR(norm("/a/b/../../", false, &e), "");
	CHECK_STR(norm("/", false, &e), ""); CHECK(e == PATH_OK);
	CHECK_STR(norm("", false, &e), ""); CHECK(e == PATH_OK);
	CHECK_STR(norm("a/..b/...", false, &e), "a/..b/...");                        /* only exactly ".." is special */
	CHECK_STR(norm("Mixed/CaSe", false, &e), "Mixed/CaSe");                       /* case preserved */
	CHECK_STR(norm("caf\xc3\xa9/x", false, &e), "caf\xc3\xa9/x");

	norm("/..", false, &e); CHECK(e == PATH_ESCAPES_ROOT);
	norm("a/../..", false, &e); CHECK(e == PATH_ESCAPES_ROOT);
	norm("a\\..\\..", true, &e); CHECK(e == PATH_ESCAPES_ROOT);
	norm("a\tb", false, &e); CHECK(e == PATH_BAD_CHAR);
	norm("a\x7f", false, &e); CHECK(e == PATH_BAD_CHAR);
	char *deep = malloc(200);
	strcpy(deep, "");
	for (int i = 0; i < 33; i++) strcat(deep, "/d");
	norm(deep, false, &e); CHECK(e == PATH_TOO_DEEP);
	deep[0] = 0;
	for (int i = 0; i < 32; i++) strcat(deep, "/d");
	norm(deep, false, &e); CHECK(e == PATH_OK);
	free(deep);
	char *longp = malloc(700);
	memset(longp, 'a', 600); longp[600] = 0;
	norm(longp, false, &e); CHECK(e == PATH_TOO_LONG);
	memset(longp, 'a', 512); longp[512] = 0;
	norm(longp, false, &e); CHECK(e == PATH_OK);
	free(longp);
	char small[4]; size_t n;
	CHECK(path_normalize("abcdef", 6, false, small, sizeof(small), &n) == PATH_BUF_TOO_SMALL);
	CHECK(path_normalize(NULL, 0, false, small, sizeof(small), &n) == PATH_EMPTY_ARG);
	CHECK(path_normalize("a", 1, false, small, 0, &n) == PATH_EMPTY_ARG);
	CHECK(path_normalize("a\0b", 3, false, small, sizeof(small), &n) == PATH_BAD_CHAR);   /* embedded NUL */

	/* Randomised: output is idempotent, has no empty or dot components, never longer than input. */
	srand(7);
	const char alpha[] = "ab./\\ AB";
	for (int it = 0; it < 200000; it++) {
		char in[40];
		int len = rand() % 38;
		for (int i = 0; i < len; i++) in[i] = alpha[rand() % (int)(sizeof(alpha) - 1)];
		in[len] = 0;
		bool bs = rand() & 1;
		char o1[PATH_MAX_LEN + 1], o2[PATH_MAX_LEN + 1];
		size_t l1, l2;
		if (path_normalize(in, (size_t)len, bs, o1, sizeof(o1), &l1) != PATH_OK) continue;
		CHECK(l1 <= (size_t)len);
		CHECK(path_normalize(o1, l1, bs, o2, sizeof(o2), &l2) == PATH_OK && l1 == l2 && !strcmp(o1, o2));
		CHECK(!strstr(o1, "//") && o1[0] != '/' && (l1 == 0 || o1[l1 - 1] != '/'));
		if (bs) CHECK(!strchr(o1, '\\'));
		/* no "." or ".." component survives */
		char *c = o1;
		while (*c) {
			char *e2 = strchr(c, '/');
			size_t cl = e2 ? (size_t)(e2 - c) : strlen(c);
			CHECK(!(cl == 1 && c[0] == '.') && !(cl == 2 && c[0] == '.' && c[1] == '.'));
			if (!e2) break;
			c = e2 + 1;
		}
	}
	TEST_DONE();
}
