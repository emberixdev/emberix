/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Cinder, the app language, as the kernel runs it.
 *
 * A .cin file holds compiled Cinder: a header, a constant pool and bytecode for a stack machine.
 * The compiler that produces it is tools/cinderbc.py; this file is the machine that runs it. The
 * split is deliberate - the kernel has no parser, no lexer and no compiler in it, so the code that
 * turns text into instructions cannot be reached from a running app at all.
 *
 * Everything an app can use is inside this struct: a fixed stack, a fixed string arena, a fixed
 * table pool, a fixed set of builtins. There is no allocation and no pointer the app can forge,
 * so the worst a bad app can do is fill its own pools and be stopped with a message. Every run
 * also has an instruction budget, so a loop that never ends stops by itself instead of taking the
 * machine with it.
 */
#ifndef CINDER_CINDER_H
#define CINDER_CINDER_H
#include <emberix/types.h>

#define CI_STACK      256      /* values on the stack, locals included */
#define CI_FRAMES     16       /* call depth */
#define CI_STRINGS    64       /* string objects */
#define CI_STRING_BYTES 4096   /* the bytes they point into */
#define CI_TABLES     32
#define CI_TABLE_FIELDS 16
#define CI_CONSTS     256
#define CI_CODE_BYTES 16384
#define CI_NAME_MAX   24
#define CI_BUILTINS   32

enum cinder_type { CI_NIL = 0, CI_NUM, CI_BOOL, CI_STR, CI_TAB };

struct cinder_str {
	uint16_t len;
	uint16_t off;              /* into the byte arena */
	bool used;
};

struct cinder_field {
	struct { uint8_t t; int64_t n; uint16_t i; } k;    /* number key, or string key index */
	struct { uint8_t t; int64_t n; uint16_t i; } v;
	bool used;
};

struct cinder_tab {
	bool used;
	unsigned n;
	struct cinder_field f[CI_TABLE_FIELDS];
};

struct cinder_val {
	uint8_t t;
	int64_t n;                 /* CI_NUM, and the index for CI_STR / CI_TAB */
	bool b;                    /* CI_BOOL */
};

struct cinder;

/* One builtin: the arguments the app pushed, and where to put the result. */
typedef bool (*cinder_builtin_fn)(struct cinder *ci, const struct cinder_val *args, unsigned argc,
				  struct cinder_val *ret);

struct cinder_builtin {
	char name[CI_NAME_MAX + 1];
	cinder_builtin_fn fn;
};

struct cinder_frame {
	uint32_t ret_ip;
	uint16_t base;             /* the stack slot the function's locals start at */
	uint8_t argc;
};

/* Where a running app's `say` output goes. The kernel points it at the app's window; a test
 * points it at a buffer it can read back. */
struct cinder_out {
	void (*write)(void *ctx, const char *text, size_t len);
	void *ctx;
};

struct cinder {
	/* the program, copied in from the file so the file can be closed again */
	uint8_t code[CI_CODE_BYTES];
	uint32_t code_len;
	struct cinder_val konst[CI_CONSTS];
	uint16_t const_count;
	uint16_t nlocals;          /* locals the top level needs */

	/* the machine */
	struct cinder_val stack[CI_STACK];
	unsigned sp;
	struct cinder_frame frames[CI_FRAMES];
	unsigned fp;
	uint32_t ip;

	/* the pools */
	struct cinder_str strs[CI_STRINGS];
	char str_bytes[CI_STRING_BYTES];
	unsigned str_used, str_head;
	struct cinder_tab tabs[CI_TABLES];

	struct cinder_builtin builtins[CI_BUILTINS];
	unsigned builtin_count;

	struct cinder_out out;

	/* what the run has done, and what stopped it */
	uint64_t steps;
	uint64_t step_limit;
	const char *error;         /* a plain sentence, or NULL */
	uint32_t error_ip;
	bool halted;
};

/* The error strings a program can stop with. */
#define CI_ERR_SYNTAX     "the file is not a compiled Cinder program"
#define CI_ERR_STEPS      "the app ran too long and was stopped (instruction budget)"
#define CI_ERR_STACK      "the app used more stack than it has"
#define CI_ERR_DEPTH      "the app called itself too deep"
#define CI_ERR_STRING     "the app used more string space than it has"
#define CI_ERR_TABLE      "the app used more tables than it has"
#define CI_ERR_TYPE       "the app used a value in a way its type does not allow"
#define CI_ERR_INDEX      "the app indexed past the end of a table"
#define CI_ERR_CALL       "the app called something that is not a function"
#define CI_ERR_BADFILE    "the file is damaged: an instruction ran past its end"
#define CI_ERR_VERSION    "the file was built for another version of the Cinder machine; rebuild it"
#define CI_ERR_DIVZERO    "the app divided by zero"

/* Load a compiled program. False when the header, the pool or the code does not add up; the
 * reason is in ci->error. */
bool cinder_load(struct cinder *ci, const uint8_t *bytes, size_t len);
/* Register a builtin under the name the compiler emitted. False when the table is full. */
bool cinder_builtin(struct cinder *ci, const char *name, cinder_builtin_fn fn);
/* Run the program. Returns false when it stopped with an error, which ci->error names. */
bool cinder_run(struct cinder *ci);
/* One instruction, for a debugger and for a test that wants to watch the machine work. The
 * program has to be loaded and its locals pushed, so use cinder_run unless you know why not. */
bool cinder_step_public(struct cinder *ci);
/* The name of the last error, for the log: "the app ran too long ...". */
const char *cinder_error(const struct cinder *ci);
/* A string value's bytes, for a builtin that needs them; NULL when it is not a string. */
const char *cinder_str_of(const struct cinder *ci, const struct cinder_val *v, size_t *len);
/* Make a string value from bytes: the app's own pool, and CI_NIL with a false return when full. */
bool cinder_make_str(struct cinder *ci, const char *bytes, size_t len, struct cinder_val *out);
/* Print one value through ci->out: `say` uses it, so a number and a string print the same way. */
void cinder_write(struct cinder *ci, const struct cinder_val *v);
/* A string's length, or a table's field count; -1 when the value has no length. */
int64_t cinder_len(const struct cinder *ci, const struct cinder_val *v);
/* The builtins every app has, in the order tools/cinderbc.py numbers them. */
void cinder_install_builtins(struct cinder *ci);

#endif
