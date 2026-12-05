/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The builtins every Cinder app has: say, abs, min, max, len, str.
 *
 * They are registered in this order, and tools/cinderbc.py numbers them in the same order, so a
 * CALLK index in a compiled file means the same call in both places. The test runs a compiled app
 * that uses all six, which is what keeps the two lists from drifting apart without anyone
 * noticing.
 *
 * Everything here is bounded: a wrong argument count is an error the app sees, a wrong type is an
 * error, and `str` writes into a fixed buffer.
 */
#include <kernel.h>
#include "cinder.h"

static bool want(struct cinder *ci, unsigned argc, unsigned n)
{
	if (argc == n)
		return true;
	ci->error = CI_ERR_CALL;
	return false;
}

static bool number_of(struct cinder *ci, const struct cinder_val *v, int64_t *out)
{
	if (v->t == CI_NUM) {
		*out = v->n;
		return true;
	}
	ci->error = CI_ERR_TYPE;
	return false;
}

static bool b_say(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	if (!want(ci, argc, 1))
		return false;
	cinder_write(ci, &args[0]);
	if (ci->out.write) {
		const char nl = '\n';
		ci->out.write(ci->out.ctx, &nl, 1);
	}
	ret->t = CI_NIL;
	ret->n = 0;
	ret->b = false;
	return true;
}

static bool b_abs(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	int64_t n = 0;
	if (!want(ci, argc, 1) || !number_of(ci, &args[0], &n))
		return false;
	ret->t = CI_NUM;
	ret->n = n < 0 ? -n : n;
	ret->b = false;
	return true;
}

static bool b_min(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	int64_t a = 0, b = 0;
	if (!want(ci, argc, 2) || !number_of(ci, &args[0], &a) || !number_of(ci, &args[1], &b))
		return false;
	ret->t = CI_NUM;
	ret->n = a < b ? a : b;
	ret->b = false;
	return true;
}

static bool b_max(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	int64_t a = 0, b = 0;
	if (!want(ci, argc, 2) || !number_of(ci, &args[0], &a) || !number_of(ci, &args[1], &b))
		return false;
	ret->t = CI_NUM;
	ret->n = a > b ? a : b;
	ret->b = false;
	return true;
}

static bool b_len(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	if (!want(ci, argc, 1))
		return false;
	int64_t n = cinder_len(ci, &args[0]);
	if (n < 0) {
		ci->error = CI_ERR_TYPE;
		return false;
	}
	ret->t = CI_NUM;
	ret->n = n;
	ret->b = false;
	return true;
}

static void capture_write(void *ctx, const char *text, size_t len)
{
	struct capture {
		char buf[40];
		size_t n;
	} *cap = ctx;
	for (size_t i = 0; i < len && cap->n + 1 < sizeof(cap->buf); i++)
		cap->buf[cap->n++] = text[i];
	cap->buf[cap->n] = '\0';
}

static bool b_str(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	if (!want(ci, argc, 1))
		return false;
	if (args[0].t == CI_STR) {
		*ret = args[0];
		return true;
	}
	/* every other value is printed by the machine's own printer, so `str` and `say` agree to
	 * the last digit and to the words for true, false, nil and a table, and nothing here needs
	 * a printf */
	struct capture {
		char buf[40];
		size_t n;
	} cap = { { 0 }, 0 };
	struct cinder_out saved = ci->out;
	ci->out.write = capture_write;
	ci->out.ctx = &cap;
	cinder_write(ci, &args[0]);
	ci->out = saved;
	if (!cinder_make_str(ci, cap.buf, cap.n, ret)) {
		ci->error = CI_ERR_STRING;
		return false;
	}
	return true;
}

void cinder_install_builtins(struct cinder *ci)
{
	/* the order is the compiler's order: do not sort these */
	cinder_builtin(ci, "say", b_say);
	cinder_builtin(ci, "abs", b_abs);
	cinder_builtin(ci, "min", b_min);
	cinder_builtin(ci, "max", b_max);
	cinder_builtin(ci, "len", b_len);
	cinder_builtin(ci, "str", b_str);
}
