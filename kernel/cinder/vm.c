/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Cinder machine: a stack machine with a fixed stack, fixed pools and a step budget.
 *
 * The instruction set is small on purpose. Every operand is a fixed-width number in the file, so
 * a damaged file cannot make the machine read outside its code buffer: every read is checked
 * against code_len, every stack pop against the stack pointer, every table write against the
 * table's field count. A run that stops stops with a sentence a person can read, and the reason is
 * kept in ci->error for the log and for the app's own window.
 */
#include <kernel.h>
#include "cinder.h"

/* The file format, shared with tools/cinderbc.py. */
#define CI_MAGIC0 'C'
#define CI_MAGIC1 'I'
#define CI_MAGIC2 'N'
#define CI_MAGIC3 '1'
/* the file format version; tools/cinderbc.py writes the same number */
#define CI_VERSION 2

enum ci_op {
	CI_NOP = 0, CI_K, CI_LOAD, CI_STORE, CI_ADD, CI_SUB, CI_MUL, CI_DIV, CI_MOD, CI_NEG,
	CI_NOT, CI_LT, CI_LE, CI_EQ, CI_NE, CI_JMP, CI_JZ, CI_JNZ, CI_CALLK, CI_CALL, CI_RET,
	CI_GETK, CI_GET, CI_SETK, CI_SET, CI_NEWT, CI_LEN, CI_CONCAT, CI_HALT, CI_DUP, CI_POP
};

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t rds16(const uint8_t *p)
{
	return (int16_t)rd16(p);
}

static int64_t rd64(const uint8_t *p)
{
	int64_t v = 0;
	for (int i = 7; i >= 0; i--)
		v = (v << 8) | (int64_t)p[i];
	return v;
}

const char *cinder_error(const struct cinder *ci)
{
	return ci && ci->error ? ci->error : "no error";
}

/*
 * The string pool: mark, sweep, compact.
 *
 * The pool is fixed, so a loop that builds strings would otherwise run out after a few dozen
 * turns. When an allocation cannot be served, the collector marks every string the app can still
 * reach (the stack, the constant pool and the table fields), frees the rest and packs the live
 * bytes down so the arena is one free run again. Values name strings by index, so a sweep never
 * moves a value; only each string's offset into the arena changes.
 */
static void mark_index(bool *live, int64_t idx)
{
	if (idx >= 0 && idx < CI_STRINGS)
		live[idx] = true;
}

static void mark_value(bool *live, const struct cinder_val *v)
{
	if (v->t == CI_STR)
		mark_index(live, v->n);
}

static void gc_strings(struct cinder *ci)
{
	bool live[CI_STRINGS];
	bool moved[CI_STRINGS];
	memset(live, 0, sizeof(live));
	memset(moved, 0, sizeof(moved));
	for (unsigned i = 0; i < ci->sp && i < CI_STACK; i++)
		mark_value(live, &ci->stack[i]);
	for (unsigned i = 0; i < ci->const_count && i < CI_CONSTS; i++)
		mark_value(live, &ci->konst[i]);
	for (unsigned t = 0; t < CI_TABLES; t++) {
		struct cinder_tab *tb = &ci->tabs[t];
		if (!tb->used)
			continue;
		for (unsigned f = 0; f < tb->n && f < CI_TABLE_FIELDS; f++) {
			struct cinder_field *fl = &tb->f[f];
			if (!fl->used)
				continue;
			if (fl->k.t == CI_STR)
				mark_index(live, fl->k.i);
			if (fl->v.t == CI_STR)
				mark_index(live, fl->v.i);
		}
	}
	for (unsigned i = 0; i < CI_STRINGS; i++) {
		if (ci->strs[i].used && !live[i]) {
			ci->strs[i].used = false;
			ci->strs[i].len = 0;
			ci->strs[i].off = 0;
		}
	}
	/* pack the live strings down in arena order, so a copy never overwrites a string it has
	 * not moved yet */
	unsigned at = 0;
	for (unsigned n = 0; n < CI_STRINGS; n++) {
		int best = -1;
		for (unsigned i = 0; i < CI_STRINGS; i++) {
			if (moved[i] || !ci->strs[i].used)
				continue;
			if (best < 0 || ci->strs[i].off < ci->strs[best].off)
				best = (int)i;
		}
		if (best < 0)
			break;
		moved[best] = true;
		struct cinder_str *str = &ci->strs[best];
		if (str->off != at)
			memmove(ci->str_bytes + at, ci->str_bytes + str->off, str->len);
		str->off = (uint16_t)at;
		at += str->len;
	}
	ci->str_used = at;
}

static bool str_alloc(struct cinder *ci, const char *bytes, size_t len, struct cinder_val *out)
{
	for (unsigned i = 0; i < CI_STRINGS; i++) {
		struct cinder_str *s = &ci->strs[i];
		if (s->used)
			continue;
		if (ci->str_used + len > CI_STRING_BYTES)
			return false;
		s->used = true;
		s->len = (uint16_t)len;
		s->off = (uint16_t)ci->str_used;
		for (size_t k = 0; k < len; k++)
			ci->str_bytes[ci->str_used + k] = bytes[k];
		ci->str_used += (unsigned)len;
		out->t = CI_STR;
		out->n = (int64_t)i;
		return true;
	}
	return false;
}

bool cinder_make_str(struct cinder *ci, const char *bytes, size_t len, struct cinder_val *out)
{
	if (!ci || !out || len > 0xFFFF)
		return false;
	if (str_alloc(ci, bytes, len, out))
		return true;
	gc_strings(ci);
	return str_alloc(ci, bytes, len, out);
}

const char *cinder_str_of(const struct cinder *ci, const struct cinder_val *v, size_t *len)
{
	if (!ci || !v || v->t != CI_STR || v->n < 0 || v->n >= CI_STRINGS)
		return NULL;
	const struct cinder_str *s = &ci->strs[v->n];
	if (!s->used)
		return NULL;
	if (len)
		*len = s->len;
	return ci->str_bytes + s->off;
}

bool cinder_builtin(struct cinder *ci, const char *name, cinder_builtin_fn fn)
{
	if (!ci || !name || !fn || ci->builtin_count >= CI_BUILTINS)
		return false;
	struct cinder_builtin *b = &ci->builtins[ci->builtin_count];
	size_t n = 0;
	while (name[n] && n < CI_NAME_MAX) {
		b->name[n] = name[n];
		n++;
	}
	b->name[n] = '\0';
	b->fn = fn;
	ci->builtin_count++;
	return true;
}

bool cinder_load(struct cinder *ci, const uint8_t *bytes, size_t len)
{
	if (!ci || !bytes)
		return false;
	/* Loading a program resets the app's own state, not the machine's wiring: the builtins
	 * installed by cinder_install_builtins() and the output sink the launcher set stay. */
	struct cinder_builtin keep_builtins[CI_BUILTINS];
	unsigned keep_count = ci->builtin_count;
	struct cinder_out keep_out = ci->out;
	memcpy(keep_builtins, ci->builtins, sizeof(keep_builtins));
	memset(ci, 0, sizeof(*ci));
	memcpy(ci->builtins, keep_builtins, sizeof(keep_builtins));
	ci->builtin_count = keep_count;
	ci->out = keep_out;
	ci->step_limit = 2000000;
	if (len < 11 || bytes[0] != CI_MAGIC0 || bytes[1] != CI_MAGIC1 || bytes[2] != CI_MAGIC2 ||
	    bytes[3] != CI_MAGIC3) {
		ci->error = CI_ERR_SYNTAX;
		return false;
	}
	if (bytes[4] != CI_VERSION) {
		ci->error = CI_ERR_VERSION;
		return false;
	}
	unsigned consts = rd16(bytes + 5);
	unsigned locals = rd16(bytes + 7);
	unsigned code = rd16(bytes + 9);
	if (consts > CI_CONSTS || locals > CI_STACK || code > CI_CODE_BYTES) {
		ci->error = CI_ERR_SYNTAX;
		return false;
	}
	size_t at = 11;
	for (unsigned i = 0; i < consts; i++) {
		if (at >= len) {
			ci->error = CI_ERR_SYNTAX;
			return false;
		}
		uint8_t type = bytes[at++];
		struct cinder_val *v = &ci->konst[i];
		if (type == CI_NUM) {
			if (at + 8 > len) {
				ci->error = CI_ERR_SYNTAX;
				return false;
			}
			v->t = CI_NUM;
			v->n = rd64(bytes + at);
			at += 8;
		} else if (type == CI_BOOL) {
			if (at + 1 > len) {
				ci->error = CI_ERR_SYNTAX;
				return false;
			}
			v->t = CI_BOOL;
			v->b = bytes[at++] != 0;
		} else if (type == CI_STR) {
			if (at + 2 > len) {
				ci->error = CI_ERR_SYNTAX;
				return false;
			}
			unsigned n = rd16(bytes + at);
			at += 2;
			if (at + n > len || !cinder_make_str(ci, (const char *)(bytes + at), n, v)) {
				ci->error = CI_ERR_SYNTAX;
				return false;
			}
			at += n;
		} else if (type == CI_NIL) {
			v->t = CI_NIL;
			v->n = 0;
		} else {
			ci->error = CI_ERR_SYNTAX;
			return false;
		}
	}
	if (at + code > len) {
		ci->error = CI_ERR_SYNTAX;
		return false;
	}
	memcpy(ci->code, bytes + at, code);
	ci->code_len = code;
	ci->const_count = (uint16_t)consts;
	ci->nlocals = (uint16_t)locals;
	ci->error = NULL;
	return true;
}

/* ---------- the stack ---------- */

static bool push(struct cinder *ci, struct cinder_val v)
{
	if (ci->sp >= CI_STACK) {
		ci->error = CI_ERR_STACK;
		return false;
	}
	ci->stack[ci->sp++] = v;
	return true;
}

static bool pop(struct cinder *ci, struct cinder_val *out)
{
	if (ci->sp == 0) {
		ci->error = CI_ERR_STACK;
		return false;
	}
	*out = ci->stack[--ci->sp];
	return true;
}

static uint16_t base_of(const struct cinder *ci)
{
	return ci->fp ? ci->frames[ci->fp - 1].base : 0;
}

/* ---------- values ---------- */

static bool truthy(const struct cinder_val *v)
{
	switch (v->t) {
	case CI_NIL: return false;
	case CI_BOOL: return v->b;
	case CI_NUM: return v->n != 0;
	default: return true;
	}
}

static struct cinder_val num(int64_t n)
{
	struct cinder_val v = { CI_NUM, n, false };
	return v;
}

static bool as_num(const struct cinder_val *v, int64_t *out)
{
	if (v->t != CI_NUM)
		return false;
	*out = v->n;
	return true;
}

/* Numbers print as numbers; a string prints as itself; a table prints as its type, because a
 * script that prints a table wants to know it is one. */
void cinder_write(struct cinder *ci, const struct cinder_val *v)
{
	if (!ci->out.write)
		return;
	if (v->t == CI_STR) {
		size_t n = 0;
		const char *s = cinder_str_of(ci, v, &n);
		if (s)
			ci->out.write(ci->out.ctx, s, n);
		return;
	}
	char buf[32];
	size_t n = 0;
	if (v->t == CI_NIL) {
		const char *s = "nil";
		ci->out.write(ci->out.ctx, s, 3);
		return;
	}
	if (v->t == CI_BOOL) {
		const char *s = v->b ? "true" : "false";
		ci->out.write(ci->out.ctx, s, v->b ? 4 : 5);
		return;
	}
	if (v->t == CI_TAB) {
		const char *s = "table";
		ci->out.write(ci->out.ctx, s, 5);
		return;
	}
	/* an integer, right to left, then reversed */
	bool neg = v->n < 0;
	uint64_t m = neg ? (uint64_t)(-(v->n + 1)) + 1 : (uint64_t)v->n;
	do {
		buf[n++] = (char)('0' + (m % 10));
		m /= 10;
	} while (m && n < sizeof(buf) - 1);
	if (neg && n < sizeof(buf) - 1)
		buf[n++] = '-';
	char out[32];
	for (size_t i = 0; i < n; i++)
		out[i] = buf[n - 1 - i];
	ci->out.write(ci->out.ctx, out, n);
}

/* ---------- tables ---------- */

static struct cinder_tab *table_of(struct cinder *ci, const struct cinder_val *v)
{
	if (v->t != CI_TAB || v->n < 0 || v->n >= CI_TABLES)
		return NULL;
	struct cinder_tab *t = &ci->tabs[v->n];
	return t->used ? t : NULL;
}

/* The field lookup the machine actually uses: numbers and strings are the two key types. */
static bool field_get(struct cinder *ci, struct cinder_tab *t, const struct cinder_val *key,
		      struct cinder_val *out)
{
	(void)ci;
	for (unsigned i = 0; i < t->n; i++) {
		struct cinder_field *f = &t->f[i];
		if (!f->used)
			continue;
		bool same = false;
		if (key->t == CI_NUM && f->k.t == CI_NUM)
			same = f->k.n == key->n;
		else if (key->t == CI_STR && f->k.t == CI_STR)
			same = f->k.i == (uint16_t)key->n;
		if (!same)
			continue;
		out->t = f->v.t;
		out->n = f->v.n;
		out->b = false;
		return true;
	}
	out->t = CI_NIL;
	out->n = 0;
	return false;
}

static bool field_set(struct cinder *ci, struct cinder_tab *t, const struct cinder_val *key,
		      const struct cinder_val *value)
{
	for (unsigned i = 0; i < t->n; i++) {
		struct cinder_field *f = &t->f[i];
		bool same = false;
		if (key->t == CI_NUM && f->k.t == CI_NUM)
			same = f->k.n == key->n;
		else if (key->t == CI_STR && f->k.t == CI_STR)
			same = f->k.i == (uint16_t)key->n;
		if (!same)
			continue;
		f->v.t = value->t;
		f->v.n = value->n;
		return true;
	}
	if (t->n >= CI_TABLE_FIELDS) {
		ci->error = CI_ERR_TABLE;
		return false;
	}
	struct cinder_field *f = &t->f[t->n++];
	f->used = true;
	f->k.t = key->t;
	f->k.n = key->n;
	f->k.i = key->t == CI_STR ? (uint16_t)key->n : 0;
	f->v.t = value->t;
	f->v.n = value->n;
	return true;
}

/* ---------- the machine ---------- */

static bool step(struct cinder *ci);

bool cinder_run(struct cinder *ci)
{
	if (!ci || !ci->code_len) {
		if (ci)
			ci->error = CI_ERR_BADFILE;
		return false;
	}
	ci->sp = 0;
	ci->fp = 0;
	ci->ip = 0;
	ci->steps = 0;
	ci->error = NULL;
	ci->halted = false;
	/* the top level's locals start at the bottom of the stack */
	for (unsigned i = 0; i < ci->nlocals; i++) {
		struct cinder_val nil = { CI_NIL, 0, false };
		if (!push(ci, nil))
			return false;
	}
	while (!ci->halted) {
		if (ci->error)
			return false;
		if (ci->steps >= ci->step_limit) {
			ci->error = CI_ERR_STEPS;
			return false;
		}
		ci->steps++;
		uint32_t at = ci->ip;
		if (at >= ci->code_len) {
			ci->error = CI_ERR_BADFILE;
			return false;
		}
		if (!step(ci)) {
			/* a step that failed without naming an error hit a truncated instruction */
			if (!ci->error)
				ci->error = CI_ERR_BADFILE;
			ci->error_ip = at;
			return false;
		}
	}
	return true;
}

static bool step(struct cinder *ci)
{
	uint8_t op = ci->code[ci->ip++];
	struct cinder_val a, b, r;
	switch (op) {
	case CI_NOP:
		return true;
	case CI_K: {
		if (ci->ip + 2 > ci->code_len)
			return false;
		unsigned idx = rd16(ci->code + ci->ip);
		ci->ip += 2;
		if (idx >= ci->const_count) {
			ci->error = CI_ERR_BADFILE;
			return false;
		}
		return push(ci, ci->konst[idx]);
	}
	case CI_LOAD: {
		if (ci->ip + 2 > ci->code_len)
			return false;
		unsigned slot = rd16(ci->code + ci->ip);
		ci->ip += 2;
		uint32_t at = (uint32_t)base_of(ci) + slot;
		if (at >= ci->sp) {
			ci->error = CI_ERR_STACK;
			return false;
		}
		return push(ci, ci->stack[at]);
	}
	case CI_STORE: {
		if (ci->ip + 2 > ci->code_len)
			return false;
		unsigned slot = rd16(ci->code + ci->ip);
		ci->ip += 2;
		if (!pop(ci, &a))
			return false;
		uint32_t at = (uint32_t)base_of(ci) + slot;
		if (at >= ci->sp) {
			ci->error = CI_ERR_STACK;
			return false;
		}
		ci->stack[at] = a;
		return true;
	}
	case CI_ADD:
	case CI_SUB:
	case CI_MUL:
	case CI_DIV:
	case CI_MOD:
	case CI_LT:
	case CI_LE:
	case CI_EQ:
	case CI_NE: {
		if (!pop(ci, &b) || !pop(ci, &a))
			return false;
		if (op == CI_EQ || op == CI_NE) {
			bool same = false;
			if (a.t == b.t) {
				switch (a.t) {
				case CI_NIL: same = true; break;
				case CI_NUM: same = a.n == b.n; break;
				case CI_BOOL: same = a.b == b.b; break;
				case CI_STR: {
					size_t an = 0, bn = 0;
					const char *as = cinder_str_of(ci, &a, &an);
					const char *bs = cinder_str_of(ci, &b, &bn);
					same = as && bs && an == bn && !memcmp(as, bs, an);
					break;
				}
				default: same = a.n == b.n; break;
				}
			}
			r.t = CI_BOOL;
			r.b = op == CI_EQ ? same : !same;
			r.n = 0;
			return push(ci, r);
		}
		if (op == CI_ADD && (a.t == CI_STR || b.t == CI_STR)) {
			size_t an = 0, bn = 0;
			const char *as = cinder_str_of(ci, &a, &an);
			const char *bs = cinder_str_of(ci, &b, &bn);
			if (!as || !bs || an + bn > 512) {
				ci->error = CI_ERR_TYPE;
				return false;
			}
			char buf[512];
			memcpy(buf, as, an);
			memcpy(buf + an, bs, bn);
			if (!cinder_make_str(ci, buf, an + bn, &r)) {
				ci->error = CI_ERR_STRING;
				return false;
			}
			return push(ci, r);
		}
		int64_t x = 0, y = 0;
		if (!as_num(&a, &x) || !as_num(&b, &y)) {
			ci->error = CI_ERR_TYPE;
			return false;
		}
		switch (op) {
		/* unsigned arithmetic, so an overflow wraps at 64 bits instead of being undefined
		 * behaviour in C: the app sees a number, never a trap */
		case CI_ADD: return push(ci, num((int64_t)((uint64_t)x + (uint64_t)y)));
		case CI_SUB: return push(ci, num((int64_t)((uint64_t)x - (uint64_t)y)));
		case CI_MUL: return push(ci, num((int64_t)((uint64_t)x * (uint64_t)y)));
		case CI_DIV:
			if (y == 0) {
				ci->error = CI_ERR_DIVZERO;
				return false;
			}
			/* the one quotient C does not define */
			if (y == -1)
				return push(ci, num((int64_t)(0 - (uint64_t)x)));
			return push(ci, num(x / y));
		case CI_MOD:
			if (y == 0) {
				ci->error = CI_ERR_DIVZERO;
				return false;
			}
			if (y == -1)
				return push(ci, num(0));
			return push(ci, num(x % y));
		case CI_LT: r.t = CI_BOOL; r.b = x < y; r.n = 0; return push(ci, r);
		default: r.t = CI_BOOL; r.b = x <= y; r.n = 0; return push(ci, r);
		}
	}
	case CI_NEG: {
		if (!pop(ci, &a))
			return false;
		int64_t x = 0;
		if (!as_num(&a, &x)) {
			ci->error = CI_ERR_TYPE;
			return false;
		}
		return push(ci, num(-x));
	}
	case CI_NOT: {
		if (!pop(ci, &a))
			return false;
		r.t = CI_BOOL;
		r.b = !truthy(&a);
		r.n = 0;
		return push(ci, r);
	}
	case CI_JMP:
	case CI_JZ:
	case CI_JNZ: {
		if (ci->ip + 2 > ci->code_len)
			return false;
		int16_t off = rds16(ci->code + ci->ip);
		ci->ip += 2;
		bool take = true;
		if (op != CI_JMP) {
			if (!pop(ci, &a))
				return false;
			take = truthy(&a) == (op == CI_JNZ);
		}
		if (take) {
			int32_t target = (int32_t)ci->ip + off;
			if (target < 0 || (uint32_t)target >= ci->code_len) {
				ci->error = CI_ERR_BADFILE;
				return false;
			}
			ci->ip = (uint32_t)target;
		}
		return true;
	}
	case CI_CALLK: {
		if (ci->ip + 2 > ci->code_len)
			return false;
		unsigned idx = ci->code[ci->ip];
		unsigned argc = ci->code[ci->ip + 1];
		ci->ip += 2;
		if (idx >= ci->builtin_count) {
			ci->error = CI_ERR_CALL;
			return false;
		}
		if (ci->sp < argc) {
			ci->error = CI_ERR_STACK;
			return false;
		}
		struct cinder_val args[8];
		if (argc > 8) {
			ci->error = CI_ERR_CALL;
			return false;
		}
		for (unsigned i = 0; i < argc; i++)
			args[i] = ci->stack[ci->sp - argc + i];
		ci->sp -= argc;
		struct cinder_val ret = { CI_NIL, 0, false };
		if (!ci->builtins[idx].fn(ci, args, argc, &ret))
			return false;
		if (ci->error)
			return false;
		return push(ci, ret);
	}
	case CI_CALL: {
		/* target, argument count, and the callee's own local count: the frame gets that many
		 * slots, so a function's locals never land in its caller's. */
		if (ci->ip + 4 > ci->code_len)
			return false;
		unsigned target = rd16(ci->code + ci->ip);
		unsigned argc = ci->code[ci->ip + 2];
		unsigned nlocals = ci->code[ci->ip + 3];
		ci->ip += 4;
		if (ci->fp >= CI_FRAMES) {
			ci->error = CI_ERR_DEPTH;
			return false;
		}
		if (ci->sp < argc || target >= ci->code_len || nlocals < argc) {
			ci->error = target >= ci->code_len || nlocals < argc ? CI_ERR_BADFILE : CI_ERR_STACK;
			return false;
		}
		unsigned base = ci->sp - argc;
		if (base + nlocals > CI_STACK) {
			ci->error = CI_ERR_STACK;
			return false;
		}
		struct cinder_val nil = { CI_NIL, 0, false };
		while (ci->sp < base + nlocals) {
			if (!push(ci, nil))
				return false;
		}
		struct cinder_frame *f = &ci->frames[ci->fp++];
		f->ret_ip = ci->ip;
		f->base = (uint16_t)base;
		f->argc = (uint8_t)argc;
		ci->ip = target;
		return true;
	}
	case CI_RET: {
		if (!pop(ci, &r))
			return false;
		if (ci->fp == 0) {
			/* the top level returned: the program is done */
			ci->halted = true;
			return true;
		}
		struct cinder_frame *f = &ci->frames[--ci->fp];
		ci->sp = f->base;
		ci->ip = f->ret_ip;
		return push(ci, r);
	}
	case CI_GETK:
	case CI_SETK: {
		if (ci->ip + 2 > ci->code_len)
			return false;
		unsigned idx = rd16(ci->code + ci->ip);
		ci->ip += 2;
		if (idx >= ci->const_count) {
			ci->error = CI_ERR_BADFILE;
			return false;
		}
		struct cinder_val key = ci->konst[idx];
		if (op == CI_GETK) {
			if (!pop(ci, &a))
				return false;
			struct cinder_tab *t = table_of(ci, &a);
			if (!t) {
				ci->error = CI_ERR_TYPE;
				return false;
			}
			struct cinder_val out;
			field_get(ci, t, &key, &out);
			return push(ci, out);
		}
		if (!pop(ci, &b) || !pop(ci, &a))
			return false;
		struct cinder_tab *t = table_of(ci, &a);
		if (!t) {
			ci->error = CI_ERR_TYPE;
			return false;
		}
		return field_set(ci, t, &key, &b);
	}
	case CI_GET: {
		/* the stack holds the table, then the key */
		if (!pop(ci, &b) || !pop(ci, &a))
			return false;
		struct cinder_tab *t = table_of(ci, &a);
		if (!t) {
			ci->error = CI_ERR_TYPE;
			return false;
		}
		struct cinder_val out;
		field_get(ci, t, &b, &out);
		return push(ci, out);
	}
	case CI_SET: {
		/* the stack holds the table, then the key, then the value */
		if (!pop(ci, &r) || !pop(ci, &b) || !pop(ci, &a))
			return false;
		struct cinder_tab *t = table_of(ci, &a);
		if (!t) {
			ci->error = CI_ERR_TYPE;
			return false;
		}
		return field_set(ci, t, &b, &r);
	}
	case CI_NEWT: {
		if (ci->ip + 1 > ci->code_len)
			return false;
		unsigned n = ci->code[ci->ip++];
		if (ci->sp < n) {
			ci->error = CI_ERR_STACK;
			return false;
		}
		unsigned slot = CI_TABLES;
		for (unsigned i = 0; i < CI_TABLES; i++)
			if (!ci->tabs[i].used) {
				slot = i;
				break;
			}
		if (slot == CI_TABLES) {
			ci->error = CI_ERR_TABLE;
			return false;
		}
		struct cinder_tab *t = &ci->tabs[slot];
		memset(t, 0, sizeof(*t));
		t->used = true;
		for (unsigned i = 0; i < n; i++) {
			struct cinder_val item = ci->stack[ci->sp - n + i];
			struct cinder_val key = num((int64_t)i + 1);
			if (!field_set(ci, t, &key, &item))
				return false;
		}
		ci->sp -= n;
		r.t = CI_TAB;
		r.n = (int64_t)slot;
		r.b = false;
		return push(ci, r);
	}
	case CI_LEN: {
		if (!pop(ci, &a))
			return false;
		if (a.t == CI_STR) {
			size_t n = 0;
			if (!cinder_str_of(ci, &a, &n)) {
				ci->error = CI_ERR_TYPE;
				return false;
			}
			return push(ci, num((int64_t)n));
		}
		struct cinder_tab *t = table_of(ci, &a);
		if (!t) {
			ci->error = CI_ERR_TYPE;
			return false;
		}
		return push(ci, num((int64_t)t->n));
	}
	case CI_CONCAT: {
		if (ci->ip + 1 > ci->code_len)
			return false;
		unsigned n = ci->code[ci->ip++];
		if (n == 0 || ci->sp < n) {
			ci->error = CI_ERR_STACK;
			return false;
		}
		char buf[512];
		size_t used = 0;
		for (unsigned i = 0; i < n; i++) {
			struct cinder_val *v = &ci->stack[ci->sp - n + i];
			size_t len = 0;
			const char *s = cinder_str_of(ci, v, &len);
			if (!s) {
				ci->error = CI_ERR_TYPE;
				return false;
			}
			if (used + len > sizeof(buf)) {
				ci->error = CI_ERR_STRING;
				return false;
			}
			memcpy(buf + used, s, len);
			used += len;
		}
		ci->sp -= n;
		if (!cinder_make_str(ci, buf, used, &r)) {
			ci->error = CI_ERR_STRING;
			return false;
		}
		return push(ci, r);
	}
	case CI_DUP:
		if (ci->sp == 0) {
			ci->error = CI_ERR_STACK;
			return false;
		}
		return push(ci, ci->stack[ci->sp - 1]);
	case CI_POP:
		if (!pop(ci, &a))
			return false;
		return true;
	case CI_HALT:
		ci->halted = true;
		return true;
	}
	ci->error = CI_ERR_BADFILE;
	return false;
}

int64_t cinder_len(const struct cinder *ci, const struct cinder_val *v)
{
	if (!ci || !v)
		return -1;
	if (v->t == CI_STR) {
		size_t n = 0;
		if (!cinder_str_of(ci, v, &n))
			return -1;
		return (int64_t)n;
	}
	if (v->t == CI_TAB) {
		if (v->n < 0 || v->n >= CI_TABLES || !ci->tabs[v->n].used)
			return -1;
		return (int64_t)ci->tabs[v->n].n;
	}
	return -1;
}

/* One instruction, for a debugger and for a test that wants to watch the machine work. */
bool cinder_step_public(struct cinder *ci)
{
	return ci ? step(ci) : false;
}
