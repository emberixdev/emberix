/* SPDX-License-Identifier: Apache-2.0 */
/* msvcrt: what the gate serves from the C runtime, and what it refuses, with the reason. */
#include <kernel.h>
#include "msvcrt.h"
#include "win32.h"
#include "cup.h"

#define MSABI_CAST(f) ((uint64_t(*)(void))(uintptr_t)(f))

/* A chunk small enough for the gate's bounce buffer, so a copy through the kernel works whatever
 * the program's pages look like: 512 bytes of bounce, and half of it is the margin. */
#define MSVCRT_CHUNK 256u

struct msvcrt_entry {
	const char *name;
	uint64_t (*fn)(void);        /* NULL: not bound, and the decision says why */
	const char *decision;
};

/* What the program said it was, and the math-error handler it registered. Read back through these
 * rather than only written, so the values are state this module can be asked about instead of a
 * write nothing looks at. */
static uint64_t app_type;
uint64_t msvcrt_app_type(void) { return app_type; }

static uint64_t math_error_handler;
uint64_t msvcrt_math_error_handler(void) { return math_error_handler; }

static uint64_t __attribute__((ms_abi)) crt_set_app_type(uint64_t type)
{
	/* Recorded, not acted on: nothing in this runtime branches on console vs GUI. The value is
	 * kept because a later line may want to know what the program said it was. */
	app_type = type;
	return 0;
}

static uint64_t __attribute__((ms_abi)) crt_set_user_matherr(uint64_t fn)
{
	math_error_handler = fn;
	return 0;
}

static uint64_t __attribute__((ms_abi)) crt_adjust_fdiv(void)
{
	/* 32-bit Windows adjusts the x87 control word here to use the SSE divide. There is no x87
	 * state to adjust on this machine: the kernel is built without it and the program's SSE
	 * control word is the default. So the call is answered, and the answer is the truth. */
	return 0;
}

static uint64_t __attribute__((ms_abi)) crt_type_info_dtor(void)
{
	/* The destructor of a type_info object: it has no members that need destroying, and every
	 * instance the CRT makes is static storage. Nothing to do, and nothing to lie about. */
	return 0;
}

static uint64_t __attribute__((ms_abi)) crt_controlfp(uint64_t newcw, uint64_t mask)
{
	/* The control word is kept so a program that reads back what it set gets what it set. It is
	 * not applied: the program's floating point runs on SSE with the default rounding, and
	 * pretending otherwise would make a rounding test pass here and fail on a real XP machine. */
	static uint64_t cw = 0x027F;
	uint64_t old = cw;
	cw = (cw & ~mask) | (newcw & mask);
	return old;
}

/* _initterm(start, end): walk an array of function pointers and call each one that is not null.
 * This is the CRT's startup, so it is the first place the kernel calls into a program on purpose.
 * The pointer size is the Cup's, not the module's: a 32-bit program's array holds four-byte
 * pointers, a 64-bit one's holds eight. The callback's own rules - which address, which return,
 * which stack, what is counted - live in the gate, not here. */
static uint64_t __attribute__((ms_abi)) crt_initterm(uint64_t start, uint64_t end)
{
	struct cup *c = cup_current();
	if (!c || end <= start)
		return 0;
	unsigned step = c->user32 ? 4u : 8u;
	unsigned called = 0;
	for (uint64_t p = start; p + step <= end; p += step) {
		uint64_t fn = 0;
		if (step == 4) {
			uint32_t f32 = 0;
			if (!w32_user_copy_in(&f32, p, sizeof f32))
				break;
			fn = f32;
		} else if (!w32_user_copy_in(&fn, p, sizeof fn)) {
			break;
		}
		if (!fn)
			continue;
		w32_callback_call(c, fn);
		called++;
	}
	return called;
}

/* The exit handlers: registered here, run by exit() through the same callback path. A pointer
 * that will not fit is refused rather than dropped - a handler a program registered and the
 * kernel forgot is a program that exits without saving what it meant to save. */
#define MSVCRT_ONEXIT_MAX 8
static uint64_t onexit_list[MSVCRT_ONEXIT_MAX];
static unsigned onexit_count;
static bool onexit_overflow_said;

static uint64_t __attribute__((ms_abi)) crt_onexit(uint64_t fn)
{
	if (!fn)
		return 0;
	if (onexit_count == MSVCRT_ONEXIT_MAX) {
		if (!onexit_overflow_said) {
			onexit_overflow_said = true;
#ifndef HOST_TEST
			kprintf("[warn] msvcrt: more than %u exit handlers registered; the rest are"
				" refused\n", (unsigned)MSVCRT_ONEXIT_MAX);
#endif
		}
		return 0;
	}
	onexit_list[onexit_count++] = fn;
	return fn;
}

static void onexit_run(void)
{
	struct cup *c = cup_current();
	while (onexit_count > 0 && c) {
		uint64_t fn = onexit_list[--onexit_count];
		w32_callback_call(c, fn);
	}
}

static uint64_t __attribute__((ms_abi)) crt_exit(uint64_t code)
{
	/* exit runs the handlers a program registered, newest first, which is what exit means; _exit
	 * below does not, which is what _exit means. */
	onexit_run();
	w32_end_program(code);
	return 0;
}

static uint64_t __attribute__((ms_abi)) crt_exit_quick(uint64_t code)
{
	w32_end_program(code);
	return 0;
}

static uint64_t __attribute__((ms_abi)) crt_purecall(void)
{
	/* A pure virtual was called: the program is broken, and the honest answer is to end it with
	 * a line that says so rather than to return into code that cannot work. */
#ifndef HOST_TEST
	kprintf("[warn] msvcrt: the program called a pure virtual function; ending it\n");
#endif
	w32_end_program(3);
	return 0;
}

/* malloc and free are the Cup's own heap with a different name on the front, not a second
 * allocator: the blocks live in the program's address space and the bookkeeping lives in a page
 * the program cannot write, which is what the heap inside the Cup already is. Two allocators in
 * one address space is a bug waiting for a program that frees what the other one handed out. */
static uint64_t __attribute__((ms_abi)) crt_malloc(uint64_t n)
{
#ifdef HOST_TEST
	(void)n;
	return 0;
#else
	struct cup *c = cup_current();
	if (!c || n == 0) {
		/* A zero here is the kind of answer that costs a boot to explain, so it explains
		 * itself: which of the two, and what the Cup's heap looked like. */
		static bool said;
		if (!said) {
			said = true;
			kprintf("[warn] msvcrt: malloc(%llu) refused: %s, heap %#llx size %#x\n",
				(unsigned long long)n, c ? "size 0" : "no Cup",
				(unsigned long long)(c ? c->heap_meta : 0),
				(unsigned)(c ? c->heap_size : 0));
		}
		return 0;
	}
	uint64_t got = cup_heap_alloc(c, (size_t)n, false);
	if (!got) {
		static bool said2;
		if (!said2) {
			said2 = true;
			kprintf("[warn] msvcrt: malloc(%llu) refused by the heap: heap %#llx"
				" size %#x base %#llx, %u refused before\n",
				(unsigned long long)n, (unsigned long long)c->heap_meta,
				(unsigned)c->heap_size, (unsigned long long)c->heap_base,
				cup_heap_refused(c));
		}
	}
	return got;
#endif
}

static uint64_t __attribute__((ms_abi)) crt_free(uint64_t p)
{
#ifdef HOST_TEST
	(void)p;
	return 0;
#else
	struct cup *c = cup_current();
	if (!c || !p)
		return 0;
	if (!cup_heap_free(c, p)) {
		/* A free of an address this Cup's heap never handed out. Ignoring it silently would
		 * hide a program bug and corrupting something would hide it worse, so it is refused
		 * and said once: a boot log that repeats it every call is noise, and a boot log that
		 * never mentions it is a lie. */
		static bool said;
		if (!said) {
			said = true;
			kprintf("[warn] msvcrt: free of %#llx, which this Cup's heap did not hand out;"
				" refused\n", (unsigned long long)p);
		}
	}
	return 0;
#endif
}

static uint64_t __attribute__((ms_abi)) crt_memcpy(uint64_t dst, uint64_t src, uint64_t n)
{
	uint8_t buf[MSVCRT_CHUNK];
	uint64_t done = 0;
	while (done < n) {
		uint64_t left = n - done;
		size_t k = left < sizeof buf ? (size_t)left : sizeof buf;
		if (!w32_user_copy_in(buf, src + done, k) ||
		    !w32_user_copy_out(dst + done, buf, k))
			return dst;                 /* a bad pointer is the program's fault: no write */
		done += k;
	}
	return dst;
}

static uint64_t __attribute__((ms_abi)) crt_memmove(uint64_t dst, uint64_t src, uint64_t n)
{
	uint8_t buf[MSVCRT_CHUNK];
	if (dst <= src || dst >= src + n) {
		/* No overlap, or the copy runs forwards anyway: one direction is enough. */
		uint64_t done = 0;
		while (done < n) {
			uint64_t left = n - done;
			size_t k = left < sizeof buf ? (size_t)left : sizeof buf;
			if (!w32_user_copy_in(buf, src + done, k) ||
			    !w32_user_copy_out(dst + done, buf, k))
				return dst;
			done += k;
		}
		return dst;
	}
	/* Overlapping and the destination is above the source: copy from the end, or the first
	 * chunk overwrites bytes the next one has not read yet. */
	uint64_t done = 0;
	while (done < n) {
		uint64_t left = n - done;
		size_t k = left < sizeof buf ? (size_t)left : sizeof buf;
		uint64_t at = n - done - k;
		if (!w32_user_copy_in(buf, src + at, k) || !w32_user_copy_out(dst + at, buf, k))
			return dst;
		done += k;
	}
	return dst;
}

static uint64_t __attribute__((ms_abi)) crt_memcmp(uint64_t a, uint64_t b, uint64_t n)
{
	uint8_t x[MSVCRT_CHUNK], y[MSVCRT_CHUNK];
	uint64_t done = 0;
	while (done < n) {
		uint64_t left = n - done;
		size_t k = left < sizeof x ? (size_t)left : sizeof x;
		if (!w32_user_copy_in(x, a + done, k) || !w32_user_copy_in(y, b + done, k))
			return 0;
		for (size_t i = 0; i < k; i++)
			if (x[i] != y[i])
				return x[i] < y[i] ? (uint64_t)-1 : 1;
		done += k;
	}
	return 0;
}

/* The table. Every name the installer imports, in the order the file imports them, with what the
 * gate does about it. A NULL fn is a decision too, and the boot prints it. */
static const struct msvcrt_entry entries[] = {
	{ "__set_app_type", MSABI_CAST(crt_set_app_type),
	  "recorded; nothing in this runtime branches on console vs GUI" },
	{ "__p__fmode", NULL,
	  "a pointer into the program's own memory for the CRT's file-mode int, and there is no CRT "
	  "data page in a Cup yet" },
	{ "__p__commode", NULL,
	  "the same: a pointer into the program's memory for the commode int, with no page to put it in" },
	{ "_adjust_fdiv", MSABI_CAST(crt_adjust_fdiv),
	  "no x87 control word to adjust: the kernel is built without x87 and the program runs on SSE" },
	{ "__setusermatherr", MSABI_CAST(crt_set_user_matherr),
	  "recorded; the runtime never reports a math error to it" },
	{ "_initterm", MSABI_CAST(crt_initterm),
	  "real: each non-null pointer in the array is called through the gate's callback path, with "
	  "the address checked against the Cup's tables and the return through a slot the kernel wrote" },
	{ "__getmainargs", NULL,
	  "fills argc/argv/env through pointers the program passes, and building them needs a "
	  "command line and a heap inside the Cup" },
	{ "_acmdln", NULL,
	  "a data import: the loader would have to write a pointer to a command-line string into the "
	  "program's image, and there is no such string yet" },
	{ "exit", MSABI_CAST(crt_exit),
	  "ends the program through the same path as ExitProcess" },
	{ "_XcptFilter", NULL,
	  "there is no exception delivery to a 32-bit program, so there is nothing to filter" },
	{ "_exit", MSABI_CAST(crt_exit_quick),
	  "ends the program without running atexit handlers, which is what _exit means" },
	{ "_onexit", MSABI_CAST(crt_onexit),
	  "recorded, and exit runs it through the same callback path; more than eight is refused, "
	  "said once, and returns 0 so the program knows" },
	{ "__dllonexit", MSABI_CAST(crt_onexit),
	  "the same registration: a DLL's exit list is the same list here, because one Cup is one "
	  "program" },
	{ "_except_handler3", NULL,
	  "no structured exception handling: a handler that is registered and never entered is worse "
	  "than a name that is refused" },
	{ "??1type_info@@UAE@XZ", MSABI_CAST(crt_type_info_dtor),
	  "a destructor with nothing to destroy: every type_info is static storage" },
	{ "memcpy", MSABI_CAST(crt_memcpy),
	  "real, through the Cup's tables in 256-byte chunks; a bad pointer writes nothing" },
	{ "free", MSABI_CAST(crt_free),
	  "the Cup's own heap: blocks in the program's space, bookkeeping in a page the program "
	  "cannot write; a pointer the heap did not hand out is refused and said once" },
	{ "malloc", MSABI_CAST(crt_malloc),
	  "the same heap, from the other side: it is the Cup's allocator with another name, not a "
	  "second allocator in the same address space" },
	{ "memmove", MSABI_CAST(crt_memmove),
	  "real, and it copies backwards when the ranges overlap and the destination is above" },
	{ "memcmp", MSABI_CAST(crt_memcmp),
	  "real, in the same chunks, and it stops at the first byte that differs" },
	{ "_purecall", MSABI_CAST(crt_purecall),
	  "ends the program with a line saying a pure virtual was called" },
	{ "_CxxThrowException", NULL,
	  "no C++ unwinding: a throw has nowhere to go" },
	{ "__CxxFrameHandler", NULL,
	  "the other half of that: a frame handler with no unwinder to call it" },
	{ "_controlfp", MSABI_CAST(crt_controlfp),
	  "kept and read back, not applied: the program's floating point is SSE with the default "
	  "rounding, and a rounding test should fail here rather than pass for the wrong reason" },
};

#define ENTRY_COUNT (sizeof(entries) / sizeof(entries[0]))

unsigned msvcrt_count(void)
{
	return (unsigned)ENTRY_COUNT;
}

const char *msvcrt_name(unsigned i)
{
	return i < ENTRY_COUNT ? entries[i].name : NULL;
}

const char *msvcrt_decision(unsigned i)
{
	return i < ENTRY_COUNT ? entries[i].decision : NULL;
}

uint64_t (*msvcrt_fn(unsigned i))(void)
{
	return i < ENTRY_COUNT ? entries[i].fn : NULL;
}

unsigned msvcrt_bound_count(void)
{
	unsigned n = 0;
	for (unsigned i = 0; i < ENTRY_COUNT; i++)
		if (entries[i].fn)
			n++;
	return n;
}

unsigned msvcrt_find(const char *name)
{
	if (!name)
		return 0;
	for (unsigned i = 0; i < ENTRY_COUNT; i++)
		if (entries[i].fn && !strcmp(entries[i].name, name))
			return i + 1;
	return 0;
}

void msvcrt_print_decisions(void)
{
#ifdef HOST_TEST
	/* A host test has no console and no boot log; the table is data, and the tests read it
	 * through the accessors instead of through the screen. */
	return;
#else
	unsigned bound = msvcrt_bound_count();
	kprintf("       msvcrt: %u imports, %u served, %u refused; a refused name is not bound at"
		" all, so a program that needs it fails at load rather than at the call\n",
		(unsigned)ENTRY_COUNT, bound, (unsigned)ENTRY_COUNT - bound);
	for (unsigned i = 0; i < ENTRY_COUNT; i++)
		kprintf("       msvcrt: %-24s %s: %s\n", entries[i].name,
			entries[i].fn ? "served" : "refused", entries[i].decision);
#endif
}
