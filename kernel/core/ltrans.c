/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "ltrans.h"
#include "../cinder/cinder.h"

struct lt_module {
	char dll[LT_NAME];
	const uint8_t *blob;
	size_t size;
};

static struct lt_module mods[LT_MODULES];
static unsigned nmods;
static struct lt_export exps[LT_EXPORTS];
static unsigned nexps;
static unsigned ncalls, nfails;
static const char *last_err = "";
static struct cinder machine;

/* what the builtins see during one run */
static const char *cur_name;
static const char *cur_sig;
static const uint64_t *cur_args;
static unsigned cur_argc;
static bool have_ret;
static struct cinder_val ret_num;
static char ret_str[256];
static size_t ret_len;
static bool ret_is_str;

static char lower(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool same_ci(const char *a, const char *b)
{
	while (*a && lower(*a) == lower(*b)) {
		a++;
		b++;
	}
	return *a == *b;
}

static bool same(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static void copy(char *d, size_t cap, const char *s)
{
	size_t i = 0;
	while (s[i] && i + 1 < cap) {
		d[i] = s[i];
		i++;
	}
	d[i] = 0;
}

void lt_reset(void)
{
	nmods = 0;
	nexps = 0;
	ncalls = 0;
	nfails = 0;
	last_err = "";
}

static bool b_export(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		     struct cinder_val *ret)
{
	(void)args;
	(void)argc;
	return cinder_make_str(ci, cur_name, strlen(cur_name), ret);
}

/* arg(n): the n-th argument of the signature, as the type the signature says. */
static bool b_arg(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	if (argc != 1 || args[0].t != CI_NUM || args[0].n < 1) {
		ci->error = CI_ERR_TYPE;
		return false;
	}
	unsigned want = (unsigned)args[0].n - 1, k = 0;
	for (const char *p = cur_sig; *p && *p != '>'; p++, k++) {
		if (k != want)
			continue;
		if (k >= cur_argc) {
			ci->error = CI_ERR_INDEX;
			return false;
		}
		if (*p == 'i') {
			ret->t = CI_NUM;
			ret->n = (int64_t)cur_args[k];
			ret->b = false;
			return true;
		}
		if (*p == 's') {
			const char *s = (const char *)(uintptr_t)cur_args[k];
			size_t n = 0;
			if (!s) {
				ci->error = CI_ERR_TYPE;
				return false;
			}
			while (s[n] && n < 255)
				n++;
			if (!cinder_make_str(ci, s, n, ret)) {
				ci->error = CI_ERR_STRING;
				return false;
			}
			return true;
		}
	}
	ci->error = CI_ERR_INDEX;
	return false;
}

static bool b_ret(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	if (argc != 1) {
		ci->error = CI_ERR_TYPE;
		return false;
	}
	have_ret = true;
	if (args[0].t == CI_STR) {
		size_t n = 0;
		const char *s = cinder_str_of(ci, &args[0], &n);
		if (!s)
			s = "";
		ret_len = n < sizeof(ret_str) - 1 ? n : sizeof(ret_str) - 1;
		memcpy(ret_str, s, ret_len);
		ret_str[ret_len] = 0;
		ret_is_str = true;
	} else {
		ret_num = args[0];
		ret_is_str = false;
	}
	ret->t = CI_NIL;
	ret->n = 0;
	ret->b = false;
	return true;
}

static bool run_module(const struct lt_module *m, const char *name, const char *sig,
		       const uint64_t *args, unsigned argc)
{
	memset(&machine, 0, sizeof(machine));
	if (!cinder_load(&machine, m->blob, m->size)) {
		last_err = cinder_error(&machine);
		return false;
	}
	cinder_install_builtins(&machine);
	cinder_builtin(&machine, "export", b_export);
	cinder_builtin(&machine, "arg", b_arg);
	cinder_builtin(&machine, "ret", b_ret);
	machine.step_limit = 20000;
	cur_name = name;
	cur_sig = sig;
	cur_args = args;
	cur_argc = argc;
	have_ret = false;
	ret_is_str = false;
	if (!cinder_run(&machine)) {
		last_err = cinder_error(&machine);
		return false;
	}
	if (!have_ret) {
		last_err = "the module returned nothing for that export";
		return false;
	}
	return true;
}

int lt_register(const char *dll, const uint8_t *blob, size_t size)
{
	if (!dll || !blob || nmods >= LT_MODULES)
		return -1;
	struct lt_module *m = &mods[nmods];
	copy(m->dll, sizeof(m->dll), dll);
	m->blob = blob;
	m->size = size;
	if (!run_module(m, "?", "", NULL, 0) || !ret_is_str)
		return -1;
	/* "Name:sig,Name:sig" */
	int found = 0;
	size_t i = 0;
	while (i < ret_len) {
		struct lt_export *e = &exps[nexps];
		size_t n = 0;
		while (i < ret_len && ret_str[i] != ':' && n + 1 < sizeof(e->name))
			e->name[n++] = ret_str[i++];
		e->name[n] = 0;
		if (i < ret_len && ret_str[i] == ':')
			i++;
		size_t s = 0;
		while (i < ret_len && ret_str[i] != ',' && s + 1 < sizeof(e->sig))
			e->sig[s++] = ret_str[i++];
		e->sig[s] = 0;
		if (i < ret_len && ret_str[i] == ',')
			i++;
		if (!n || nexps >= LT_EXPORTS)
			return -1;
		copy(e->dll, sizeof(e->dll), dll);
		e->module = (int)nmods;
		nexps++;
		found++;
	}
	nmods++;
	return found;
}

unsigned lt_export_count(void)
{
	return nexps;
}

const struct lt_export *lt_export_at(unsigned i)
{
	return i < nexps ? &exps[i] : NULL;
}

int lt_find(const char *dll, const char *proc)
{
	if (!dll || !proc)
		return -1;
	for (unsigned i = 0; i < nexps; i++)
		if (same_ci(exps[i].dll, dll) && same(exps[i].name, proc))
			return (int)i;
	return -1;
}

uint64_t lt_call(int slot, const uint64_t *args, unsigned argc)
{
	if (slot < 0 || (unsigned)slot >= nexps) {
		last_err = "no such translated export";
		nfails++;
		return 0;
	}
	const struct lt_export *e = &exps[slot];
	ncalls++;
	if (argc > 4)
		argc = 4;
	if (!run_module(&mods[e->module], e->name, e->sig, args, argc)) {
		nfails++;
		return 0;
	}
	const char *gt = e->sig;
	while (*gt && *gt != '>')
		gt++;
	char kind = *gt == '>' ? gt[1] : 'i';
	unsigned nargs = (unsigned)(gt - e->sig);
	if (kind == 'S') {
		/* the buffer and its size are the two registers after the signature's arguments */
		if (!ret_is_str || nargs + 2 > argc || !args[nargs]) {
			last_err = "a string result needs a buffer and a size after the arguments";
			nfails++;
			return 0;
		}
		char *buf = (char *)(uintptr_t)args[nargs];
		uint64_t cap = args[nargs + 1];
		if (cap == 0) {
			last_err = "the result buffer has no room";
			nfails++;
			return 0;
		}
		size_t n = ret_len < cap - 1 ? ret_len : (size_t)cap - 1;
		memcpy(buf, ret_str, n);
		buf[n] = 0;
		return n;
	}
	if (ret_is_str || ret_num.t != CI_NUM) {
		last_err = "the module returned the wrong kind of value";
		nfails++;
		return 0;
	}
	return (uint64_t)ret_num.n;
}

unsigned lt_calls(void)
{
	return ncalls;
}

unsigned lt_failures(void)
{
	return nfails;
}

const char *lt_last_error(void)
{
	return last_err;
}
