/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include <emberix/layout.h>
#include "win32.h"
#include "msvcrt.h"
#include "pe.h"
#include "../gui/apps.h"
#include "../gui/wm.h"
#include "../gui/surface.h"
#include "msgq.h"
#include "ltrans.h"
#include "dll.h"
#include "../route/apimap.h"
#include "../fs/vfs.h"
#include "../gpu/glapi.h"
#include "ntver.h"
#include "grants.h"
#include "cup.h"   /* cup_has_cap: the capability policy below is compiled in host builds too */
#include <emberix/spark_gui.h>

#ifdef HOST_TEST
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#endif

#ifndef HOST_TEST
#include "pe_load.h"
#include "dll.h"
#include "cup.h"
#include "up.h"
#include "../mm/pmm.h"
#include <emberix/spark_gui.h>
#include "../mm/vmm.h"
#include "../mm/heap.h"
/*
 * The kernel runs a Win32 program the way the test bed does: its own code, in ring 0, with
 * every import bound to the personality's functions below. That is NOT isolated: a program can
 * write anywhere. It lives in one fixed arena the linker maps read/write/execute (the rest of
 * memory is never executable), and runs on a stack of its own. The ring-3 route (win32_start_in_cup)
 * is still there for programs whose imports are `syscall` stubs.
 */
#define snprintf ksnprintf
#include "kjmp.h"
#define jmp_buf kjmp_buf
#define setjmp ksetjmp
#define longjmp klongjmp
extern char __pexec_start[], __pexec_end[];
static uint8_t pe_stack[65536] __attribute__((aligned(16)));
#endif

/* ---------- the import table, walked the same way in both paths ---------- */

struct win32_import {
	char dll[32];
	char name[48];
	uint32_t iat_rva;
	uint32_t slot;                 /* which entry of that DLL's IAT */
};

static void read_name(const uint8_t *image, size_t size, const struct pe_image *img, uint32_t rva,
		      char *out, size_t cap)
{
	size_t n = 0;
	for (;;) {
		uint32_t off = pe_rva_to_off(img, rva + (uint32_t)n, 1);
		if (off == PE_OFF_NONE || off >= size || n + 1 >= cap)
			break;
		char c = (char)image[off];
		if (!c)
			break;
		out[n++] = c;
	}
	out[n] = '\0';
}

/* Fill `list` with every imported function, in the order the image lists them. */
/* How many imports one image may have. A hand-written test program uses about 32; a real GL
 * program imports a good many more, and a silent truncation here would leave IAT entries pointing
 * at nothing, so the number is stated once and the loader refuses to bind past it. */
/*
 * How many imports one program may have. walk_imports stops when the list is full, so a program
 * with more would load with IAT slots nobody wrote - a call through address 0 much later, with
 * nothing in the log to say why. Every caller therefore treats "the list is full" as a refusal
 * with a name, which is the only honest reading of a table that small.
 */
#define WIN32_MAX_IMPORTS 48

static unsigned walk_imports(const uint8_t *image, size_t size, const struct pe_image *img,
			     struct win32_import *list, unsigned max)
{
	uint32_t dsz = 0;
	uint32_t dir = pe_dir_off(img, PE_DIR_IMPORT, &dsz);
	if (dir == PE_OFF_NONE || dir >= size)
		return 0;
	unsigned n = 0;
	for (unsigned d = 0; d < 32 && n < max; d++) {
		uint32_t at = dir + d * 20;
		if (at + 20 > size)
			break;
		uint32_t int_rva = (uint32_t)image[at] | ((uint32_t)image[at + 1] << 8) |
				   ((uint32_t)image[at + 2] << 16) | ((uint32_t)image[at + 3] << 24);
		uint32_t name_rva = (uint32_t)image[at + 12] | ((uint32_t)image[at + 13] << 8) |
				    ((uint32_t)image[at + 14] << 16) |
				    ((uint32_t)image[at + 15] << 24);
		uint32_t iat_rva = (uint32_t)image[at + 16] | ((uint32_t)image[at + 17] << 8) |
				   ((uint32_t)image[at + 18] << 16) |
				   ((uint32_t)image[at + 19] << 24);
		if (!name_rva && !iat_rva)
			break;                        /* the null descriptor */
		char dll[32];
		read_name(image, size, img, name_rva, dll, sizeof(dll));
		uint32_t thunk_rva = int_rva ? int_rva : iat_rva;
		/* The stride and the entry width are the image's, not the kernel's: a PE32's thunk
		 * table holds four-byte entries, and reading it eight bytes at a time would see every
		 * second import and call the odd ones padding. */
		unsigned tw = img->pe32 ? 4u : 8u;
		for (unsigned s = 0; s < 64 && n < max; s++) {
			uint32_t off = pe_rva_to_off(img, thunk_rva + s * tw, tw);
			if (off == PE_OFF_NONE || off + tw > size)
				break;
			uint64_t e = 0;
			for (int k = (int)tw - 1; k >= 0; k--)
				e = (e << 8) | image[off + (unsigned)k];
			if (!e)
				break;
			bool by_ordinal = tw == 4 ? (e & 0x80000000ull) != 0
						  : (e & 0x8000000000000000ull) != 0;
			if (by_ordinal) {
				list[n].dll[0] = '\0';   /* an import by ordinal */
				list[n].name[0] = '\0';
			} else {
				uint32_t hn = pe_rva_to_off(img, (uint32_t)e, 3);
				if (hn == PE_OFF_NONE || hn + 3 > size)
					break;
				size_t len = 0;
				while (hn + 2 + len < size && image[hn + 2 + len] && len < 47) {
					list[n].name[len] = (char)image[hn + 2 + len];
					len++;
				}
				list[n].name[len] = '\0';
			}
			size_t dl = 0;
			while (dll[dl] && dl < sizeof(list[n].dll) - 1) {
				list[n].dll[dl] = dll[dl];
				dl++;
			}
			list[n].dll[dl] = '\0';
			list[n].iat_rva = iat_rva + s * tw;
			list[n].slot = s;
			n++;
		}
	}
	return n;
}

/* The shared import check: every import the image declares, asked of the personality's binding
 * table (and the Lua translator behind it), exactly as a run binds them. The same code answers in
 * the kernel and on the host, so what it says is what a run would find. */
uint64_t host_import_thunk(const char *dll, const char *name);

bool win32_check_imports(const uint8_t *image, size_t size, struct win32_import_check *out)
{
	memset(out, 0, sizeof(*out));
	struct pe_image img;
	if (!image || pe_parse(&img, image, size) != PE_OK)
		return false;
	struct win32_import list[WIN32_MAX_IMPORTS];
	out->declared = walk_imports(image, size, &img, list, WIN32_MAX_IMPORTS);
	if (out->declared >= WIN32_MAX_IMPORTS) {
		/* the list filled before the image ran out: the imports past it were never looked at,
		 * and this says so rather than reporting a program that has no such import */
		out->unresolved++;
		snprintf(out->first_missing, sizeof(out->first_missing), "more than %d imports",
			 WIN32_MAX_IMPORTS);
		return true;
	}
	for (unsigned i = 0; i < out->declared; i++) {
		if (host_import_thunk(list[i].dll, list[i].name)) {
			out->resolved++;
			continue;
		}
		out->unresolved++;
		if (!out->first_missing[0])
			snprintf(out->first_missing, sizeof(out->first_missing), "%.24s!%.36s", list[i].dll,
				 list[i].name[0] ? list[i].name : "#ordinal");
	}
	return true;
}

#ifndef HOST_TEST
/* ---------- the kernel's load report ---------- */

bool win32_load(const uint8_t *image, size_t size, struct win32_result *out)
{
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));
	if (!image || size < 0x40) {
		snprintf(out->failed, sizeof(out->failed), "no image");
		return false;
	}
	struct pe_image img;
	enum pe_err e = pe_parse(&img, image, size);
	if (e != PE_OK) {
		snprintf(out->failed, sizeof(out->failed), "parse: %s", pe_err_str(e));
		return false;
	}
	struct win32_import_check ic;
	(void)win32_check_imports(image, size, &ic);
	out->imports = ic.declared;
	out->denied = ic.unresolved;
	out->base = img.image_base;
	out->entry = img.image_base + img.entry_rva;
	if (ic.unresolved) {
		snprintf(out->failed, sizeof(out->failed), "unsupported import %s", ic.first_missing);
		return false;
	}
	out->loaded = true;
	return true;
}
#else
/* The kernel's path needs address spaces to map into; a host build has none, so the same
 * call parses the image and reports what it would load, which keeps the shell linkable in
 * the host tests. */
bool win32_load(const uint8_t *image, size_t size, struct win32_result *out)
{
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));
	if (!image || size < 0x40) {
		snprintf(out->failed, sizeof(out->failed), "no image");
		return false;
	}
	struct pe_image img;
	enum pe_err e = pe_parse(&img, image, size);
	if (e != PE_OK) {
		snprintf(out->failed, sizeof(out->failed), "parse: %s", pe_err_str(e));
		return false;
	}
	struct win32_import list[WIN32_MAX_IMPORTS];
	out->imports = walk_imports(image, size, &img, list, WIN32_MAX_IMPORTS);
	if (out->imports >= WIN32_MAX_IMPORTS) {
		snprintf(out->failed, sizeof(out->failed), "more than %d imports", WIN32_MAX_IMPORTS);
		return false;
	}
	out->base = img.image_base;
	out->entry = img.image_base + img.entry_rva;
	out->loaded = true;
	return true;
}
#endif

/* ---------- the test bed's path: the program's own code runs ---------- */



#ifdef HOST_TEST
static void *exec_alloc(size_t n)
{
	void *m = mmap(NULL, n, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return m == MAP_FAILED ? NULL : m;
}
static void exec_free(void *m, size_t n) { munmap(m, n); }
static size_t exec_cap(void) { return (size_t)1 << 30; }
#else
static void *exec_alloc(size_t n)
{
	size_t cap = (size_t)(__pexec_end - __pexec_start);
	if (n > cap)
		return NULL;
	memset(__pexec_start, 0, n);
	return __pexec_start;
}
static void exec_free(void *m, size_t n) { (void)m; (void)n; }
static size_t exec_cap(void) { return (size_t)(__pexec_end - __pexec_start); }
#endif

#ifdef HOST_TEST
static void *gate_alloc(size_t n) { return calloc(1, n); }
static void gate_free(void *p) { free(p); }
#else
static void *gate_alloc(size_t n) { return kzalloc(n); }
static void gate_free(void *p) { kfree(p); }
#endif

static jmp_buf back_to_runner;
static bool in_run;                 /* an entry point is on the stack: ExitProcess may unwind to it */
static struct win32_result last_run; /* what the program's callbacks report into after its entry returned */
static struct win32_result *current;
static const uint8_t *loaded_image;
static uint64_t loaded_base;
static size_t loaded_size;
static void *kept_image;          /* the last image, still mapped for its windows to paint from */
static size_t kept_span;

/* What the last win32_run() bound, and where, so a host test can see the import address table
 * after the fact - a program that jumps to a bad slot dies inside its own code and there is no
 * stack to read. Debug aid only; nothing in the kernel path uses it. */
static struct {
	char dll[32];
	char name[48];
	uint32_t iat_rva;
	uint64_t thunk;
} dbg_bindings[WIN32_MAX_IMPORTS];
static unsigned dbg_bind_count;

/* What the last run's image holds at an RVA, for a test that needs to read a program's data
 * after its loop has ended (the image stays mapped for its windows). Debug aid only. */
static uint8_t *img_at(uint64_t va);
/* Ring-3 gate state: when gate_ok is set, every pointer a program hands in is a user address of
 * the Cup it runs in, and is checked against that Cup's ranges before the kernel touches it. */
static bool (*gate_ok)(uint64_t va, uint64_t len);
/* a writable page in the program's own space, for glGetString; 0 outside a Cup */
static uint64_t gate_scratch_va;
static void (*gate_exit_fn)(int code);

static uint8_t *img_at_n(uint64_t va, uint64_t n);

uint64_t win32_dbg_peek(uint32_t rva)
{
	uint64_t v = 0;
	uint8_t *p = img_at(loaded_base + rva);
	if (!p)
		return 0;
	memcpy(&v, p, 8);
	return v;
}

unsigned win32_dbg_bind_count(void)
{
	return dbg_bind_count;
}

uint32_t win32_dbg_bind_rva(unsigned i)
{
	return i < dbg_bind_count ? dbg_bindings[i].iat_rva : 0;
}

uint64_t win32_dbg_bind_thunk(unsigned i)
{
	return i < dbg_bind_count ? dbg_bindings[i].thunk : 0;
}

const char *win32_dbg_bind_name(unsigned i)
{
	return i < dbg_bind_count ? dbg_bindings[i].name : "";
}

/* The eight bytes an import slot holds in the mapped image, or 0 when it is out of range. */
uint64_t win32_dbg_slot(uint32_t rva)
{
	if (!loaded_image || (size_t)rva + 8 > loaded_size)
		return 0;
	uint64_t v = 0;
	for (int k = 7; k >= 0; k--)
		v = (v << 8) | loaded_image[rva + (unsigned)k];
	return v;
}

/* A UTF-16 string inside the loaded image, as ASCII the window manager can draw. */
static void wide_at(uint64_t va, char *out, size_t cap)
{
	size_t n = 0;
	if (gate_ok) {
		for (;;) {
			uint8_t *q = n + 1 < cap ? img_at_n(va + n * 2, 2) : NULL;
			if (!q)
				break;
			unsigned ch = q[0] | ((unsigned)q[1] << 8);
			if (ch == 0)
				break;
			out[n++] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
		}
		goto done;
	}
	if (va < loaded_base)
		goto done;
	uint64_t off = va - loaded_base;
	while (off + 1 < loaded_size && n + 1 < cap) {
		unsigned lo = loaded_image[off], hi = loaded_image[off + 1];
		unsigned ch = lo | (hi << 8);
		if (ch == 0)
			break;
		out[n++] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
		off += 2;
	}
done:
	out[n] = '\0';
}

/* The program calls with the Win64 convention (rcx, rdx, r8, r9), so the stubs that stand in
 * for its imports are declared ms_abi: a plain C function would read rdi and rsi instead. */

/* user32!MessageBoxW(hwnd, text, caption, type) -> IDOK */
static uint64_t __attribute__((ms_abi)) host_message_box(uint64_t hwnd, uint64_t text, uint64_t caption, uint64_t type)
{
	char t[160], c[80];
	(void)hwnd;
	(void)type;
	wide_at(text, t, sizeof(t));
	wide_at(caption, c, sizeof(c));
	if (app_dialog(c[0] ? c : "Program", t))
		current->windows++;
	return 1;
}

/* The windows a running program owns, with the queue each one reads its messages from. The
 * window procedure is the program's own code address, taken from the class it registered: the
 * personality never calls a procedure the program did not hand it. */
/* The owner id a Win32 window carries. In the kernel that is the cup the program runs in; the
 * test bed has no cups, so it uses one constant id, which is the same value the kernel path will
 * pass once a program's imports have a ring-3 gate. */

#define WIN32_WINDOWS 4
#define WIN32_CLASSES 4

struct win32_class {
	bool used;
	char name[40];
	uint64_t wndproc;
};

struct win32_window {
	bool used;
	uint64_t hwnd;
	uint64_t wndproc;
	int win;                        /* the Hearth window id */
	int menu;                       /* index into wmenus, -1 for none */
	struct msgq q;
	uint32_t *back;                 /* ring-3 programs: the window's retained pixels */
	struct surface bsurf;
	int bw, bh;
	/* The client rect the window manager hands this window to paint into. It is the only
	 * honest answer to GetClientRect: bw and bh are the size the program asked for, which
	 * includes the frame the window manager draws around the client area. */
	int cw, ch;
	bool paint_queued;
};

/* A menu in this personality is one flat bar of items, which is what a Notepad-class program
 * actually uses: CreateMenu, AppendMenuW with MF_STRING, SetMenu. MF_POPUP submenus are not
 * modelled and AppendMenuW says so by keeping only the label and the command id. */
#define WIN32_MENUS 4
#define WIN32_MENU_ITEMS 8
#define WIN32_MENU_H 20
struct win32_menu {
	bool used;
	int count;
	uint32_t id[WIN32_MENU_ITEMS];
	char label[WIN32_MENU_ITEMS][24];
};

static struct win32_class wclasses[WIN32_CLASSES];
static struct win32_window wwindows[WIN32_WINDOWS];
static struct win32_menu wmenus[WIN32_MENUS];

static struct win32_menu *menu_at(uint64_t h)
{
	uint64_t i = h - 0x200;
	if (h < 0x200 || i >= WIN32_MENUS || !wmenus[i].used)
		return NULL;
	return &wmenus[i];
}
static uint64_t next_hwnd = 0x00010001;
static bool quit_posted;
static uint32_t quit_code;
static const unsigned *pending_keys;
static unsigned pending_count, pending_at;
static const int *pending_clicks;      /* x0, y0, x1, y1, ... */
static unsigned pending_click_count, pending_click_at;
static uint32_t tick_ms;

/* The host test bed runs the program's own code in this process, so the program's stack is this
 * thread's stack: a MSG, a WNDCLASSEXW or a buffer the program built on its stack is a valid
 * pointer that is simply not inside the image. Everything else must be inside the image, which
 * is what the kernel's own address space would enforce. */
#ifdef HOST_TEST
static uintptr_t host_stack_lo, host_stack_hi;
#endif

static bool click_to_message(struct win32_window *sw, int x, int y);

static void note_host_stack(void)
{
#ifdef HOST_TEST
	struct rlimit rl;
	uintptr_t here = (uintptr_t)&rl;      /* a local: inside this thread's stack */
	uint64_t lim = 8u << 20;
	if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY &&
	    rl.rlim_cur > (1u << 20))
		lim = rl.rlim_cur;
	/* A program's stack frame during a paint is often ABOVE the frame that started the run: the
	 * paint happens inside a later wm_render() from a shallower caller, so a window that only
	 * reached a page past this frame refused the PAINTSTRUCT and TextOutW then drew nothing.
	 * The stack grows down, so everything from a megabyte above this frame to the rlimit below
	 * it belongs to the program. */
	host_stack_hi = here + (1u << 20);
	host_stack_lo = here > lim ? here - lim : 0;
#endif
}

/* Every run starts the way a fresh process would: no registered classes, no windows, nothing
 * posted. The keys the test bed was handed are the one thing that survives, because they are
 * given to win32_run() before it starts. */
static void reset_run_state(void)
{
	win32_paths_reset();
	if (kept_image) {
		exec_free(kept_image, kept_span);
		kept_image = NULL;
		kept_span = 0;
		loaded_image = NULL;
		loaded_base = 0;
		loaded_size = 0;
	}
	/* the windows the last program opened belong to it: close them, so no window is left
	 * painting from a slot this run is about to reuse */
	wm_close_owner(WIN32_CUP_OWNER);
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (wwindows[i].back)
			gate_free(wwindows[i].back);
	memset(wclasses, 0, sizeof(wclasses));
	memset(wwindows, 0, sizeof(wwindows));
	memset(wmenus, 0, sizeof(wmenus));
	next_hwnd = 0x00010001;
	quit_posted = false;
	quit_code = 0;
	tick_ms = 0;
	glapi_reset();
}

static uint8_t *img_at_n(uint64_t va, uint64_t n);
/* Writing into a program's memory: the same rule as reading it. The address is a number, the
 * range is checked writable, and the bytes are copied out through that Cup's own tables - the
 * kernel's window on a frame, or page by page for a range that spans one. */
static bool img_put_n(uint64_t va, const void *src, uint64_t n)
{
#ifdef HOST_TEST
	/* One address space in a host test, and no gate: the program's address is the test's own
	 * memory, which is how img_at_n treats it there too. */
	(void)gate_ok;
	memcpy((void *)(uintptr_t)va, src, (size_t)n);
	return true;
#else
	struct cup *c = cup_current();
	if (!gate_ok || !c)
		return false;
	struct up p = up_make(va);
	if (!up_range_ok(c, p, (size_t)n, true))
		return false;
	return up_copy_out(c, p, src, (size_t)n);
#endif
}

/* A program's string, copied into the kernel a window at a time. The gate serves one call at a
 * time, so these buffers are single-use rather than per-thread. PROG_STR_MAX is the largest
 * string any of these calls will handle; past it the call is refused by name rather than
 * quietly truncated. */
#define PROG_STR_MAX 4096
static uint8_t prog_str_a[PROG_STR_MAX];
static uint16_t prog_wide_out[PROG_STR_MAX];
static uint8_t prog_byte_out[PROG_STR_MAX * 3];
static uint8_t cmp_a1[PROG_STR_MAX], cmp_a2[PROG_STR_MAX];

/* A NUL-terminated program string, copied one unit at a time. The copy stops at the terminator
 * it finds, so it never reads past the end of the string the caller gave us - a window copy
 * would read up to a window past it, which is a read of memory the program may not own. */
static size_t prog_copy_cstr(uint64_t va, uint8_t *dst, size_t max)
{
	size_t i = 0;
	while (i < max) {
		const uint8_t *p = img_at_n(va + i, 1);
		if (!p)
			return (size_t)-1;
		dst[i] = p[0];
		if (!p[0])
			return i;
		i++;
	}
	return (size_t)-1;              /* no terminator inside the bound */
}

static size_t prog_copy_wstr(uint64_t va, uint16_t *dst, size_t max_units)
{
	size_t i = 0;
	while (i < max_units) {
		const uint8_t *p = img_at_n(va + i * 2, 2);
		if (!p)
			return (size_t)-1;
		dst[i] = (uint16_t)(p[0] | (p[1] << 8));
		if (!dst[i])
			return i;
		i++;
	}
	return (size_t)-1;
}

static size_t prog_copy_in(uint64_t va, void *dst, size_t n)
{
	size_t done = 0;
	uint8_t *d = dst;
	while (done < n) {
		size_t k = n - done > 512 ? 512 : n - done;
		const uint8_t *p = img_at_n(va + done, k);
		if (!p)
			break;
		memcpy(d + done, p, k);
		done += k;
	}
	return done;
}

static uint8_t *img_at(uint64_t va)
{
	return img_at_n(va, 80);
}

/* A page of the gate's own, for a range that spans a page boundary and so cannot be handed back
 * as one window. The gate is single-threaded: one call at a time is being served. */
#ifndef HOST_TEST
static uint8_t gate_bounce[512];
#endif

static uint8_t *img_at_n(uint64_t va, uint64_t n)
{
	if (gate_ok) {
		/* A program's address is not an address here: the call runs on the kernel's tables.
		 * The bytes are reached through that Cup's own tables and the kernel's window on the
		 * frame - never by following the program's pointer, which is what this used to do and
		 * what faulted the moment the call stopped running on the program's tables. */
		if (!gate_ok(va, n))
			return NULL;
#ifdef HOST_TEST
		/* The host test runs everything in one address space, so there is nothing to
		 * translate: the program's address is the test's own memory. */
		return (uint8_t *)(uintptr_t)va;
#else
		struct cup *c = cup_current();
		if (!c)
			return NULL;
		size_t avail = 0;
		void *w = vmm_window(&c->space, va, &avail);
		if (w && n <= avail)
			return (uint8_t *)w;
		if (n > sizeof gate_bounce)
			return NULL;
		return cup_copy_in(c, gate_bounce, va, n) ? gate_bounce : NULL;
#endif
	}
	if (loaded_image && va >= loaded_base) {
		uint64_t off = va - loaded_base;
		if (off < loaded_size)
			return (uint8_t *)(uintptr_t)(loaded_image + off);
	}
#ifdef HOST_TEST
	if (host_stack_lo && va >= host_stack_lo && va < host_stack_hi)
		return (uint8_t *)(uintptr_t)va;
#else
	/* a pointer into the stack the program is running on (its locals, a PAINTSTRUCT, a MSG):
	 * within a few KiB below this frame or the callers above it */
	uintptr_t fa = (uintptr_t)__builtin_frame_address(0);
	if (va + 4096 >= fa && va < fa + 65536)
		return (uint8_t *)(uintptr_t)va;
#endif
	return NULL;
}

static struct win32_window *win_by_hwnd(uint64_t hwnd)
{
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (wwindows[i].used && wwindows[i].hwnd == hwnd)
			return &wwindows[i];
	return NULL;
}

static struct win32_window *win_first(void)
{
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (wwindows[i].used)
			return &wwindows[i];
	return NULL;
}

/* The Win32 window the person is looking at: the one whose window manager window has the focus.
 * A typed character is meant for that window and for no other. */
static struct win32_window *win_focused(void)
{
	struct wm_window *f = wm_focused();
	if (!f)
		return NULL;
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (wwindows[i].used && wwindows[i].win == f->id)
			return &wwindows[i];
	return NULL;
}

/* ---- GDI: what a program draws into, and where -------------------------------------------------
 *
 * A window is painted by the desktop, not by the program's own timing: wm_render calls the paint
 * callback below for the window's client rectangle, and that is where the program's WndProc gets
 * WM_PAINT. While it runs, the device context is the surface being drawn into plus the origin of
 * that client area, and the GDI calls below draw through it. Outside a paint there is no device
 * context, and a GDI call returns 0 rather than drawing somewhere arbitrary.
 */
static struct surface *paint_surface;
static int paint_ox, paint_oy, paint_w, paint_h;
static bool paint_in;
uint32_t dbg_paints, dbg_glyphs;
static uint32_t gdi_text_colour, gdi_bk_colour;

static uint32_t gdi_rgb_from_colorref(uint32_t c)
{
	/* COLORREF is 0x00BBGGRR */
	return gui_rgb((uint8_t)(c & 0xFF), (uint8_t)((c >> 8) & 0xFF), (uint8_t)((c >> 16) & 0xFF));
}

static void queue_paint(struct win32_window *sw);

/* A window's pixels are kept for it: the program draws into them and the desktop copies them out.
 * They are allocated at the window's creation size and grown here, because a window can grow - the
 * maximise button, or a screen change - and a buffer that never grows leaves the new area undrawn.
 * The cap is the work area, which is the largest a window can be, so a window that cannot grow says
 * which limit it hit rather than being drawn in half. */
static bool grow_back(struct win32_window *sw, int w, int h)
{
	if (w <= sw->bw && h <= sw->bh)
		return true;
	int ax = 0, ay = 0, aw = 0, ah = 0;
	wm_work_area(&ax, &ay, &aw, &ah);
	if (aw > 0 && ah > 0 && (w > aw || h > ah)) {
		kprintf("win32: a window may not grow past the work area (%d x %d): %d x %d asked for\n",
			aw, ah, w, h);
		return false;
	}
	uint32_t *nb = gate_alloc((size_t)w * (size_t)h * 4);
	if (!nb) {
		kprintf("win32: no memory for a window's pixels: %u KiB for %d x %d; the window keeps "
			"%d x %d\n", (unsigned)((size_t)w * (size_t)h * 4 / 1024), w, h, sw->bw, sw->bh);
		return false;
	}
	/* what the program already drew stays where it was: the new area is white until the program
	 * paints it, and a frame of blank window is not something to show on the way */
	uint32_t white = gui_rgb(0xFF, 0xFF, 0xFF);
	for (int i = 0; i < w * h; i++)
		nb[i] = white;
	for (int r = 0; r < sw->bh; r++)
		for (int c = 0; c < sw->bw; c++)
			nb[(size_t)r * (size_t)w + (size_t)c] = sw->back[(size_t)r * (size_t)sw->bw + (size_t)c];
	gate_free(sw->back);
	sw->back = nb;
	sw->bw = w;
	sw->bh = h;
	surf_init(&sw->bsurf, sw->back, w, h, w);
	return true;
}

static void win32_paint_window(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	struct win32_window *sw = ctx;
	if (!sw || !sw->used || !sw->wndproc || (!loaded_image && !sw->back))
		return;
	int top = y, hh = h;
	/* The client the window has, not the one it is being animated through. A paint during the open
	 * animation hands the program an in-between rectangle, and a program that lays out from
	 * GetClientRect then lays out to a size it is about to grow out of. */
	int tw = 0, th = 0;
	struct wm_window *ww = wm_find(sw->win);
	if (ww) {
		int tx = 0, ty = 0;
		wm_content_rect(ww, &tx, &ty, &tw, &th);
	}
	if (tw < 1 || th < 1) {
		/* No window manager to ask, or a window it has not laid out yet: a program that cannot
		 * be told a better rectangle still paints the one it was given. */
		tw = w;
		th = h;
	}
	/* Only a window that keeps its own pixels has anything to grow. A program painting straight
	 * into the screen has no buffer here, and giving it one would send it down the retained path
	 * where nothing paints it. */
	if (sw->back) {
		int had_w = sw->bw, had_h = sw->bh;
		if (!grow_back(sw, tw, th))
			return;                 /* the line above says which limit was hit */
		if (sw->bw != had_w || sw->bh != had_h)
			queue_paint(sw);        /* the program has a bigger client to paint */
	}
	sw->cw = tw;
	sw->ch = th;
	if (sw->menu >= 0 && wmenus[sw->menu].used) {
		/* the menu bar is the personality's: it is drawn above the program's client area and
		 * a click on it becomes WM_COMMAND, which is what a real program expects */
		struct win32_menu *m = &wmenus[sw->menu];
		gui_fill_rect(s, x, y, w, WIN32_MENU_H, gui_rgb(0xEC, 0xE9, 0xD8));
		gui_fill_rect(s, x, y + WIN32_MENU_H - 1, w, 1, gui_rgb(0xC4, 0xC0, 0xAC));
		int tx = x + 8;
		for (int i = 0; i < m->count; i++) {
			int drawn = gui_text(s, tx, y + 3, m->label[i], strlen(m->label[i]),
					     gui_rgb(0x20, 0x20, 0x20), GUI_TRANSPARENT);
			tx += drawn * 8 + 16;
		}
		top = y + WIN32_MENU_H;
		hh = h - WIN32_MENU_H;
		if (hh < 1)
			hh = 1;
	}
	if (sw->back) {
		/* the program painted into its own pixels when it handled WM_PAINT; show them */
		int rows = hh < sw->bh ? hh : sw->bh;
		int cols = w < sw->bw ? w : sw->bw;
		for (int r = 0; r < rows; r++)
			for (int cc = 0; cc < cols; cc++) {
				int dx = x + cc, dy = top + r;
				if (dx >= s->cx0 && dx < s->cx1 && dy >= s->cy0 && dy < s->cy1)
					s->px[(size_t)dy * (size_t)s->pitch + (size_t)dx] =
						sw->back[(size_t)r * (size_t)sw->bw + (size_t)cc];
			}
		return;
	}
	paint_surface = s;
	paint_ox = x;
	paint_oy = top;
	/* the area the program may draw in is the window's client, not the rectangle an animation is
	 * passing through */
	paint_w = tw;
	paint_h = th - (sw->menu >= 0 ? WIN32_MENU_H : 0);
	if (paint_h < 1)
		paint_h = 1;
	paint_in = true;
	gdi_text_colour = gui_rgb(0x20, 0x20, 0x20);
	gdi_bk_colour = gui_rgb(0xFF, 0xFF, 0xFF);
	typedef uint64_t (*wndproc_fn)(uint64_t, uint64_t, uint64_t, uint64_t) __attribute__((ms_abi));
	wndproc_fn proc = (wndproc_fn)(uintptr_t)sw->wndproc;
	if (current)
		current->paints++;
	dbg_paints++;
	(void)proc(sw->hwnd, 0x000F, 1, 0);      /* WM_PAINT, wParam is the device context */
	paint_in = false;
	paint_surface = NULL;
}

static uint64_t class_wndproc(const char *name)
{
	for (unsigned i = 0; i < WIN32_CLASSES; i++)
		if (wclasses[i].used && !strcmp(wclasses[i].name, name))
			return wclasses[i].wndproc;
	return 0;
}

/* user32!RegisterClassExW(&WNDCLASSEXW) -> an atom. The procedure the program put in the
 * structure at +8 is the one its windows will be dispatched to. */
static uint64_t __attribute__((ms_abi)) host_register_class(uint64_t wc)
{
	uint8_t *p = img_at(wc);
	if (!p)
		return 0;
	uint64_t proc = 0;
	memcpy(&proc, p + 8, 8);
	char name[40];
	uint64_t namep = 0;
	memcpy(&namep, p + 64, 8);
	wide_at(namep, name, sizeof(name));
	for (unsigned i = 0; i < WIN32_CLASSES; i++) {
		if (wclasses[i].used && !strcmp(wclasses[i].name, name)) {
			wclasses[i].wndproc = proc;
			return i + 1;
		}
	}
	for (unsigned i = 0; i < WIN32_CLASSES; i++) {
		if (wclasses[i].used)
			continue;
		wclasses[i].used = true;
		wclasses[i].wndproc = proc;
		snprintf(wclasses[i].name, sizeof(wclasses[i].name), "%s", name);
		return i + 1;
	}
	return 0;
}

/* user32!CreateWindowExW(exstyle, class, title, style, x, y, w, h, parent, menu, inst, param)
 * The window manager is the personality's: the call opens a Hearth window with the title and
 * size the program asked for, owned by the cup the program runs in, and answers with a handle.
 * Messages posted to that handle are queued for the program and reach its window procedure. */
static uint64_t __attribute__((ms_abi)) host_create_window(uint64_t exstyle, uint64_t cls,
							   uint64_t title, uint64_t style,
							   uint64_t x, uint64_t y, uint64_t w,
							   uint64_t h, uint64_t parent,
							   uint64_t menu, uint64_t inst,
							   uint64_t param)
{
	char t[80], k[80];
	(void)exstyle;
	(void)style;
	(void)parent;
	(void)menu;
	(void)inst;
	(void)param;
	wide_at(title, t, sizeof(t));
	wide_at(cls, k, sizeof(k));
	int width = (int)(int32_t)w, height = (int)(int32_t)h;
	if (width < 120 || width > 1000)
		width = 420;
	if (height < 80 || height > 700)
		height = 220;
	struct wm_window *win = wm_open(t[0] ? t : "Window", (int)(int32_t)x, (int)(int32_t)y, width,
					height, WIN32_CUP_OWNER, false);
	if (!win)
		return 0;
	struct win32_window *sw = NULL;
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (!wwindows[i].used) {
			sw = &wwindows[i];
			break;
		}
	if (!sw) {
		/* The host's window table is fixed too. CreateWindowEx returns 0 either way, but a
		 * program that is out of slots is a different thing from a program that is wrong, and the
		 * log should say which one happened. */
		kprintf("win32: no window slot left: a PE program may have %d windows at once\n",
			WIN32_WINDOWS);
		wm_close(win->id);
		return 0;
	}
	memset(sw, 0, sizeof(*sw));
	sw->used = true;
	sw->hwnd = next_hwnd++;
	sw->win = win->id;
	sw->wndproc = class_wndproc(k);
	msgq_init(&sw->q);
	sw->menu = -1;
	if (gate_ok) {
		/* a ring-3 program cannot be called from the desktop's paint, so what it draws is kept */
		sw->back = gate_alloc((size_t)width * (size_t)height * 4);
		if (!sw->back) {
			wm_close(win->id);
			sw->used = false;
			return 0;
		}
		sw->bw = width;
		sw->bh = height;
		for (int i = 0; i < width * height; i++)
			sw->back[i] = gui_rgb(0xFF, 0xFF, 0xFF);
		surf_init(&sw->bsurf, sw->back, width, height, width);
	}
	wm_set_paint(win, win32_paint_window, sw);
	current->windows++;
	return sw->hwnd;
}

/* user32!ShowWindow(hwnd, cmd) / user32!UpdateWindow(hwnd): the window is already on the
 * screen, so these say "it is visible" and let the program get on with its loop. */
/* A ring-3 program paints when its own loop gets WM_PAINT, so a window that needs painting is
 * given that message (once; the flag clears when the loop takes it). */
static void queue_paint(struct win32_window *sw)
{
	if (!sw || !sw->back || sw->paint_queued)
		return;
	struct msg m;
	m.hwnd = sw->hwnd;
	m.id = 0x000F;
	m.wparam = 0;
	m.lparam = 0;
	if (msgq_push(&sw->q, &m))
		sw->paint_queued = true;
}

static uint64_t __attribute__((ms_abi)) host_show_window(uint64_t hwnd, uint64_t cmd)
{
	struct win32_window *sw = win_by_hwnd(hwnd);
	(void)cmd;
	if (!sw)
		return 0;
	wm_raise(sw->win);
	queue_paint(sw);
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_update_window(uint64_t hwnd)
{
	struct win32_window *uw = win_by_hwnd(hwnd);
	queue_paint(uw);
	return uw ? 1 : 0;
}

/* user32!GetMessageW(&msg, hwnd, min, max) -> 0 ends the loop, non-zero means "handle this".
 * The test bed has nothing to block on, so an empty queue ends the run; the keys the test bed
 * was given are handed over one at a time before that happens, which is the same path a real
 * key takes: the queue, then the loop, then the window procedure. */
static uint64_t __attribute__((ms_abi)) host_get_message(uint64_t msgp, uint64_t hwnd, uint64_t min,
							 uint64_t max)
{
	(void)hwnd;
	(void)min;
	(void)max;
	struct win32_window *sw = win_first();
	struct msg m;
	if (sw && msgq_pop(&sw->q, &m)) {
		if (m.id == 0x000F)
			sw->paint_queued = false;
		uint8_t msg[48];
		memset(msg, 0, sizeof msg);
		memcpy(msg + 0, &m.hwnd, 8);
		memcpy(msg + 8, &m.id, 4);
		memcpy(msg + 16, &m.wparam, 8);
		memcpy(msg + 24, &m.lparam, 8);
		uint32_t t = tick_ms;
		memcpy(msg + 32, &t, 4);
		if (!img_put_n(msgp, msg, sizeof msg)) {
			snprintf(current->failed, sizeof(current->failed),
				 "GetMessageW: bad MSG pointer");
			current->queue_ended = true;
			return 0;
		}
		current->messages++;
		return 1;
	}
	if (quit_posted) {
		current->queue_ended = true;
		return 0;
	}
	if (sw && pending_at < pending_count) {
		struct msg k;
		k.id = 0x0100;                  /* WM_KEYDOWN */
		k.wparam = pending_keys[pending_at++];
		k.lparam = 1;
		k.hwnd = sw->hwnd;
		if (msgq_push(&sw->q, &k)) {
			current->keys++;
			return host_get_message(msgp, hwnd, min, max);
		}
	}
	if (sw && pending_click_at < pending_click_count) {
		int cx = pending_clicks[pending_click_at * 2];
		int cy = pending_clicks[pending_click_at * 2 + 1];
		pending_click_at++;
		if (click_to_message(sw, cx, cy))
			return host_get_message(msgp, hwnd, min, max);
	}
	current->queue_ended = true;
	return 0;
}

/* user32!TranslateMessage(&msg): a key press becomes the character it types. This is the step a
 * text control depends on - WM_KEYDOWN is the key, WM_CHAR is the character - and it is queued
 * behind the key, so the loop sees the key first and the character after it. */
static uint64_t __attribute__((ms_abi)) host_translate_message(uint64_t msgp)
{
	uint8_t *p = img_at(msgp);
	if (!p)
		return 0;
	uint64_t hwnd = 0;
	uint32_t id = 0, vk = 0;
	memcpy(&hwnd, p + 0, 8);
	memcpy(&id, p + 8, 4);
	memcpy(&vk, p + 16, 4);
	/* printable keys type themselves; Backspace and Return are the two control keys a text
	 * field needs, and Windows turns both into WM_CHAR */
	if (id != 0x0100 || (vk < 0x20 && vk != 0x08 && vk != 0x0D) || vk > 0x7E)
		return 0;
	struct win32_window *sw = win_by_hwnd(hwnd);
	if (!sw)
		return 0;
	struct msg c;
	c.id = 0x0102;                                   /* WM_CHAR */
	c.wparam = vk;
	c.lparam = 1;
	c.hwnd = hwnd;
	if (!msgq_push(&sw->q, &c))
		return 0;
	current->chars++;
	return 1;
}

/* user32!DispatchMessageW(&msg): the window procedure the program registered, called with the
 * program's own code address. This is the call that makes a WndProc a real callback. */
static uint64_t __attribute__((ms_abi)) host_dispatch_message(uint64_t msgp)
{
	uint8_t *p = img_at(msgp);
	if (!p)
		return 0;
	uint64_t hwnd = 0, wparam = 0, lparam = 0;
	uint32_t id = 0;
	memcpy(&hwnd, p + 0, 8);
	memcpy(&id, p + 8, 4);
	memcpy(&wparam, p + 16, 8);
	memcpy(&lparam, p + 24, 8);
	struct win32_window *sw = win_by_hwnd(hwnd);
	if (!sw || !sw->wndproc)
		return 0;
	/* the program's own code, so its calling convention: the first argument is RCX, not RDI */
	typedef uint64_t (*wndproc_fn)(uint64_t, uint64_t, uint64_t, uint64_t)
		__attribute__((ms_abi));
	wndproc_fn proc = (wndproc_fn)(uintptr_t)sw->wndproc;
	current->dispatched++;
	return proc(hwnd, id, wparam, lparam);
}

static uint64_t __attribute__((ms_abi)) host_post_quit_message(uint64_t code)
{
	quit_posted = true;
	quit_code = (uint32_t)code;
	current->quit_code = quit_code;
	return 0;
}

static uint64_t __attribute__((ms_abi)) host_def_window_proc(uint64_t hwnd, uint64_t msg,
							     uint64_t wparam, uint64_t lparam)
{
	(void)hwnd;
	(void)wparam;
	(void)lparam;
	if (msg == 0x0010) {                    /* WM_CLOSE: the default is to close the window */
		quit_posted = true;
		current->quit_code = quit_code;
	}
	return 0;
}

bool win32_post_key(uint64_t hwnd, unsigned vk, uint64_t lparam)
{
	struct win32_window *sw = win_by_hwnd(hwnd);
	if (!sw)
		return false;
	struct msg m;
	m.id = 0x0100;                          /* WM_KEYDOWN */
	m.wparam = vk;
	m.lparam = lparam ? lparam : 1;
	m.hwnd = hwnd;
	return msgq_push(&sw->q, &m);
}

void win32_pending_keys(const unsigned *vks, unsigned count)
{
	pending_keys = vks;
	pending_count = count;
	pending_at = 0;
}

void win32_pending_clicks(const int *xy, unsigned count)
{
	pending_clicks = xy;
	pending_click_count = count;
	pending_click_at = 0;
}

/* A command line for GetCommandLineW. Nothing has given this run a command line, so it is
 * empty: a made-up name would be a program name no loader ever passed. The loader fills this
 * in when it has one to give. */
static uint16_t cmdline_w[] = { 0 };

/* kernel32!GetCommandLineW() -> a pointer to the wide command line, in the program's own space.
 * A pointer out of the kernel would be unreadable at ring 3, which is what this used to return. */
static uint64_t __attribute__((ms_abi)) host_get_command_line(void)
{
#ifdef HOST_TEST
	/* One address space in a host test, and no Cup: the string's own address is the answer. */
	return (uint64_t)(uintptr_t)cmdline_w;
#else
	struct cup *c = cup_current();
	if (!c)
		return 0;
	if (!c->cmdline_w)
		c->cmdline_w = cup_scratch_put(c, cmdline_w, sizeof cmdline_w, 2);
	return c->cmdline_w;
#endif
}

/* kernel32!GetTickCount() -> milliseconds since the program started.
 * There is no scheduler underneath this yet, so the count is a monotonic counter the test bed
 * keeps: it never goes backwards and it never claims time the machine did not spend. */
static uint64_t __attribute__((ms_abi)) host_get_tick_count(void)
{
	tick_ms += 16;          /* one frame's worth per call, so a spin loop still ends */
	return tick_ms;
}

/* kernel32!Sleep(ms): with a scheduler under it the thread really stops, and the desktop thread
 * gets the CPU; without one (the test bed) it returns at once, as it always did. */
static uint64_t __attribute__((ms_abi)) host_sleep(uint64_t ms)
{
#ifndef HOST_TEST
	sched_sleep_ns(ms * 1000000ULL);
#else
	(void)ms;
#endif
	return 0;
}

/* The host has no kernel heap, so these stand in for kmalloc and friends under the test harness:
 * the same contract, with a size word in front of every block so ksize() answers the question it
 * answers in the kernel. In the kernel they are the heap itself. */
#ifdef HOST_TEST
static void *win32_kmalloc(size_t n)
{
	size_t *p = malloc(n + 16);
	if (!p)
		return NULL;
	p[0] = n;
	return (char *)p + 16;
}

static void *win32_kzalloc(size_t n)
{
	void *p = win32_kmalloc(n);
	if (p)
		memset(p, 0, n);
	return p;
}

static void win32_kfree(void *q)
{
	if (q)
		free((char *)q - 16);
}

static size_t win32_ksize(const void *q)
{
	return q ? ((const size_t *)((const char *)q - 16))[0] : 0;
}
#else
#define win32_kmalloc kmalloc
#define win32_kzalloc kzalloc
#define win32_kfree   kfree
#define win32_ksize   ksize
#endif

/* The last error, one word per run. Win32 programs set it and read it back around a failing call;
 * it is cleared when a run starts so one program cannot inherit another's error. */
static uint32_t last_error;
void win32_clear_last_error(void) { last_error = 0; }

static uint64_t __attribute__((ms_abi)) host_set_last_error(uint64_t e)
{
	last_error = (uint32_t)e;
	return 0;
}

static uint64_t __attribute__((ms_abi)) host_get_last_error(void)
{
	return last_error;
}

/* kernel32!GetProcessHeap(): there is one heap, so every program gets the same pseudo-handle. */
#define WIN32_PROCESS_HEAP 0x00430000u
static uint64_t __attribute__((ms_abi)) host_get_process_heap(void)
{
	return WIN32_PROCESS_HEAP;
}

#ifdef HOST_TEST
/* The host build has one address space and the kernel heap, and kfree() cannot say whether a
 * pointer is one of its blocks. A program's HeapFree still has to answer honestly there, so the
 * host build keeps the same bookkeeping the Cup's heap keeps: what it handed out, and how big. */
#define WIN32_HOST_BLOCKS 512
static struct { void *p; size_t n; } host_blocks[WIN32_HOST_BLOCKS];
static unsigned host_block_count;

static int host_block_find(uint64_t p)
{
	for (unsigned i = 0; i < host_block_count; i++)
		if (host_blocks[i].p == (void *)(uintptr_t)p)
			return (int)i;
	return -1;
}

static bool host_block_add(void *p, size_t n)
{
	if (!p || host_block_count == WIN32_HOST_BLOCKS)
		return false;
	host_blocks[host_block_count].p = p;
	host_blocks[host_block_count].n = n;
	host_block_count++;
	return true;
}

/* A freed block of one size is handed back to the next request of that same size, so the
 * address-reuse check in the test program means the same thing on this build as on the Cup's
 * heap. Only an exact size match is reused: a block malloc'd for n bytes cannot serve n+16. */
static struct { void *p; size_t n; } host_freed[WIN32_HOST_BLOCKS];
static unsigned host_freed_count;

static void *host_freed_take(size_t n)
{
	for (unsigned i = 0; i < host_freed_count; i++)
		if (host_freed[i].n == n) {
			void *p = host_freed[i].p;
			host_freed[i] = host_freed[--host_freed_count];
			return p;
		}
	return NULL;
}

static void host_freed_add(void *p, size_t n)
{
	if (host_freed_count == WIN32_HOST_BLOCKS) {
		win32_kfree(p);
		return;
	}
	host_freed[host_freed_count].p = p;
	host_freed[host_freed_count].n = n;
	host_freed_count++;
}

static bool host_block_take(uint64_t p, size_t *n)
{
	int i = host_block_find(p);
	if (i < 0)
		return false;
	if (n)
		*n = host_blocks[i].n;
	host_blocks[i] = host_blocks[--host_block_count];
	return true;
}
#endif

/* HeapAlloc and GlobalAlloc are the same heap with different flags: HEAP_ZERO_MEMORY and
 * GMEM_ZEROINIT both mean "zeroed", and nothing else in the flags matters here. A zero-byte
 * request still gets a real block, because Win32 says the pointer is valid until it is freed. */
static void *win32_alloc(uint64_t flags, uint64_t size, uint32_t zero_flag)
{
	size_t n = size ? (size_t)size : 1;
#ifndef HOST_TEST
	/* A program's memory is the program's: the block comes out of the Cup's own heap, in the
	 * Cup's own address space, so a pointer it is given is one it can actually write to. The
	 * kernel heap is only for the host test, which has no Cup and one address space. */
	struct cup *c = cup_current();
	if (c && c->heap_base)
		return (void *)(uintptr_t)cup_heap_alloc(c, n, (flags & zero_flag) != 0);
#endif
#ifdef HOST_TEST
	void *p = host_freed_take(n);
	if (p) {
		if (flags & zero_flag)
			memset(p, 0, n);
	} else {
		p = (flags & zero_flag) ? win32_kzalloc(n) : win32_kmalloc(n);
	}
	if (p && !host_block_add(p, n)) {
		win32_kfree(p);
		return NULL;
	}
	return p;
#else
	return (flags & zero_flag) ? win32_kzalloc(n) : win32_kmalloc(n);
#endif
}

/* Free a program's block, and answer honestly when it is not one this heap gave out: a wrong
 * pointer must not become a wrong free. Returns false and sets ERROR_INVALID_PARAMETER. */
static bool win32_free_ptr(uint64_t p)
{
#ifndef HOST_TEST
	struct cup *c = cup_current();
	if (c && c->heap_base)
		return cup_heap_free(c, p);
#endif
#ifdef HOST_TEST
	size_t n = 0;
	if (!host_block_take(p, &n))
		return false;                  /* not this heap's block: say so, do not free it */
	host_freed_add((void *)(uintptr_t)p, n);
	return true;
#endif
	win32_kfree((void *)(uintptr_t)p);
	return true;
}

static size_t win32_ptr_size(uint64_t p)
{
#ifndef HOST_TEST
	struct cup *c = cup_current();
	if (c && c->heap_base)
		return cup_heap_size_of(c, p);
#endif
	return p ? win32_ksize((const void *)(uintptr_t)p) : 0;
}

static uint64_t __attribute__((ms_abi)) host_heap_alloc(uint64_t heap, uint64_t flags, uint64_t size)
{
	(void)heap;
	return (uint64_t)(uintptr_t)win32_alloc(flags, size, 0x00000008u /* HEAP_ZERO_MEMORY */);
}

static uint64_t __attribute__((ms_abi)) host_heap_free(uint64_t heap, uint64_t flags, uint64_t p)
{
	(void)heap;
	(void)flags;
	if (!p)
		return 1;
	if (!win32_free_ptr(p)) {
		last_error = 87;                /* ERROR_INVALID_PARAMETER */
		return 0;
	}
	return 1;
}

/* HeapSize answers from the allocator itself: ksize() knows the usable bytes behind a block, so
 * nothing is stored twice and a block allocated by one of these calls can be measured by any. */
static uint64_t __attribute__((ms_abi)) host_heap_size(uint64_t heap, uint64_t flags, uint64_t p)
{
	(void)heap;
	(void)flags;
	if (!p)
		return 0xFFFFFFFFu;
#ifdef HOST_TEST
	{
		int i = host_block_find(p);
		if (i >= 0)
			return (uint64_t)host_blocks[i].n;
		return 0;
	}
#else
	return (uint64_t)win32_ptr_size(p);
#endif
}

static uint64_t __attribute__((ms_abi)) host_global_alloc(uint64_t flags, uint64_t size)
{
	return (uint64_t)(uintptr_t)win32_alloc(flags, size, 0x00000002u /* GMEM_ZEROINIT */);
}

static uint64_t __attribute__((ms_abi)) host_global_free(uint64_t p)
{
	if (p && !win32_free_ptr(p))
		last_error = 87;                /* ERROR_INVALID_PARAMETER */
	return 0;
}

/* A global is a heap block, so its lock is itself: Lock hands the pointer back and Unlock
 * succeeds. Nothing here can move a block, so there is no handle to invalidate. */
static uint64_t __attribute__((ms_abi)) host_global_lock(uint64_t p)
{
	return p;
}

static uint64_t __attribute__((ms_abi)) host_global_unlock(uint64_t p)
{
	(void)p;
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_global_size(uint64_t p)
{
	return (uint64_t)win32_ptr_size(p);
}

/* LocalAlloc and LocalFree are the same heap again, which is what they are on Win32. */
static uint64_t __attribute__((ms_abi)) host_local_alloc(uint64_t flags, uint64_t size)
{
	return (uint64_t)(uintptr_t)win32_alloc(flags, size, 0x00000040u /* LMEM_ZEROINIT */);
}

static uint64_t __attribute__((ms_abi)) host_local_free(uint64_t p)
{
	if (p && !win32_free_ptr(p))
		last_error = 87;                /* ERROR_INVALID_PARAMETER */
	return 0;
}

/* Sync and identity. There is one thread, so a critical section is a counter and the interlocked
 * pair are real atomics on the program's own memory; TLS is a small table of words. None of that
 * is a lie about what exists. WaitForSingleObject is the one that has to refuse: with no scheduler
 * behind it, returning WAIT_OBJECT_0 would tell a program a wait happened when it did not, so it
 * fails and sets ERROR_NOT_SUPPORTED. */
#define WIN32_TLS_SLOTS 64
#define WIN32_WAIT_FAILED 0xFFFFFFFFu
#define WIN32_ERROR_NOT_SUPPORTED 50u

static uint64_t win32_tls[WIN32_TLS_SLOTS];
static bool win32_tls_used[WIN32_TLS_SLOTS];

void win32_sync_reset(void)
{
	for (int i = 0; i < WIN32_TLS_SLOTS; i++) {
		win32_tls[i] = 0;
		win32_tls_used[i] = false;
	}
}

/* Per-site counters for the pointer sites converted to the gate. A converted site that nothing
 * calls is not a tested site: the boot prints these at the end, so "converted" and "exercised"
 * are two different lines in the log rather than one claim. */
enum { GS_INIT_CS, GS_DEL_CS, GS_ENTER_CS, GS_LEAVE_CS, GS_ILOCK_INC, GS_ILOCK_DEC,
       GS_SETFP, GS_VEREX, GS_CMP_A, GS_CMP_W, GS_MB2W, GS_W2MB, GS_COUNT };
static unsigned gate_sites[GS_COUNT];
#ifndef HOST_TEST
static const char *const gate_site_names[GS_COUNT] = {
	"InitCriticalSection", "DeleteCriticalSection", "EnterCriticalSection", "LeaveCriticalSection",
	"InterlockedIncrement", "InterlockedDecrement", "SetFilePointer", "GetVersionEx",
	"CompareStringA", "CompareStringW", "MultiByteToWideChar", "WideCharToMultiByte",
};
#endif

/* The Cup the gate is running for. Outside the guard below because the call path, w32_gate_call,
 * is compiled in a host build too: a host test builds no entry page, so this stays NULL and a
 * capability check sees a Cup with no caps - the same answer a call from an unknown Cup gets. */
static struct cup *gate_cup;
#ifndef HOST_TEST
/* The gate's entry page (built by w32_gate_thunk below): what each slot dispatches to, and how
 * many calls the gate refused because they did not come from an entry the kernel wrote. */
static uint32_t gate_slot_sel[CUP_GATE_SLOTS];
static bool gate_slot_disp[CUP_GATE_SLOTS];
static unsigned gate_slot_count;
static unsigned gate_refused_page;
static unsigned gate_refused_bytes;
static unsigned gate32_accepted, gate32_refused_page, gate32_refused_bytes;
/* A slot whose selector the kernel never wrote is a call the kernel cannot name, so it is refused
 * and counted here rather than dispatched as selector 0 and answered with a zero. */
static unsigned gate32_refused_sel;
#endif

void win32_gate_sites_print(void)
{
#ifndef HOST_TEST
	/* The host tests have no console: there the counters are read by a test, and the line that
	 * matters is the one a boot prints. */
	kprintf("       gate: ");
	for (int i = 0; i < GS_COUNT; i++)
		kprintf("%s %u%s", gate_site_names[i], gate_sites[i], i + 1 < GS_COUNT ? ", " : "\n");
	kprintf("       gate: %u entries, %u calls refused from outside the entry page, "
		"%u from inside a slot but not at its syscall\n",
		gate_slot_count, gate_refused_page, gate_refused_bytes);
#endif
}

/* A read-modify-write on a program's 32-bit word, through the gate. The gate serves one call at
 * a time and a Cup is one thread, so the read and the write cannot interleave with another of
 * these; if Cups ever run in parallel this is the line that has to become a real atomic. */
static bool prog_rmw_u32(uint64_t va, int32_t delta, uint32_t *out)
{
	uint32_t v;
	const uint8_t *p = img_at_n(va, sizeof v);
	if (!p) {
#ifndef HOST_TEST
		kprintf("[warn] gate: a read-modify-write could not read %#llx\n",
			(unsigned long long)va);
#endif
		return false;
	}
	memcpy(&v, p, sizeof v);
	v = (uint32_t)(v + delta);
	if (!img_put_n(va, &v, sizeof v)) {
#ifndef HOST_TEST
		kprintf("[warn] gate: a read-modify-write could not write %#llx\n",
			(unsigned long long)va);
#endif
		return false;
	}
	if (out)
		*out = v;
	return true;
}

/*
 * The Windows critical section, field for field. RTL_CRITICAL_SECTION is DebugInfo, LockCount,
 * RecursionCount, OwningThread, LockSemaphore, SpinCount, and the counts mean what Microsoft's
 * own documentation says they mean: LockCount is -1 while the section is free and counts up while
 * it is held, RecursionCount counts how many times the owner has entered it. An uncontended
 * EnterCriticalSection therefore takes LockCount from -1 to 0 and RecursionCount from 0 to 1 -
 * not a plain counter starting at 0, which is what this used to implement and what the test used
 * to assert. A 32-bit program has a four-byte DebugInfo, so its counts start at +4.
 */
#ifdef HOST_TEST
/* The host test has no Cup: it checks the bookkeeping, on the 64-bit layout. */
static size_t cs_lock_off(void) { return 8; }
static size_t cs_size(void) { return 40; }
#else
static size_t cs_lock_off(void)
{
	struct cup *c = cup_current();
	return (c && c->user32) ? 4u : 8u;
}

static size_t cs_size(void)
{
	struct cup *c = cup_current();
	return (c && c->user32) ? 24u : 40u;
}
#endif

static bool cs_get(uint64_t cs, size_t off, int32_t *v)
{
	const uint8_t *q = img_at_n(cs + off, sizeof *v);
	if (!q)
		return false;
	memcpy(v, q, sizeof *v);
	return true;
}

static bool cs_put(uint64_t cs, size_t off, int32_t v)
{
	return img_put_n(cs + off, &v, sizeof v);
}

static uint64_t __attribute__((ms_abi)) host_init_critical_section(uint64_t cs)
{
	gate_sites[GS_INIT_CS]++;
	if (cs) {
		uint8_t zero[40];
		memset(zero, 0, sizeof zero);
		if (img_put_n(cs, zero, cs_size()))
			cs_put(cs, cs_lock_off(), -1);
	}
	return 0;
}

static uint64_t __attribute__((ms_abi)) host_delete_critical_section(uint64_t cs)
{
	gate_sites[GS_DEL_CS]++;
	if (cs) {
		uint8_t zero[40];
		memset(zero, 0, sizeof zero);
		img_put_n(cs, zero, cs_size());
	}
	return 0;
}

/* Enter and Leave keep the documented bookkeeping. With one thread there is nothing to block, so
 * this is the uncontended path only: LockCount and RecursionCount both go up on entry, and on
 * the last leave the owner is cleared and LockCount comes back down. A real implementation would
 * have to make the increment atomic and wake a waiter; this says so rather than pretending. */
static uint64_t __attribute__((ms_abi)) host_enter_critical_section(uint64_t cs)
{
	gate_sites[GS_ENTER_CS]++;
	if (cs) {
		size_t lo = cs_lock_off();
		int32_t lock = 0, rec = 0;
		int32_t owner = 0;
		if (cs_get(cs, lo, &lock) && cs_get(cs, lo + 4, &rec) && cs_get(cs, lo + 8, &owner)) {
			/* An uncontended take moves LockCount -1 -> 0. A thread that already owns the
			 * section only raises its own recursion count: LockCount counts ownership, not
			 * entries, and it is the last Leave that brings it back down to -1. */
			if (!(owner == 1 && rec > 0)) {
				cs_put(cs, lo, lock + 1);
				cs_put(cs, lo + 8, 1);  /* OwningThread: this kernel's only thread */
			}
			cs_put(cs, lo + 4, rec + 1);
		}
	}
	return 0;
}

static uint64_t __attribute__((ms_abi)) host_leave_critical_section(uint64_t cs)
{
	gate_sites[GS_LEAVE_CS]++;
	if (cs) {
		size_t lo = cs_lock_off();
		int32_t lock = 0, rec = 0;
		if (cs_get(cs, lo, &lock) && cs_get(cs, lo + 4, &rec) && rec > 0) {
			/* The recursion count falls on every Leave; the ownership count falls only
			 * when the owner lets go of the section entirely, which is what puts LockCount
			 * back to -1. */
			cs_put(cs, lo + 4, rec - 1);
			if (rec == 1) {
				cs_put(cs, lo + 8, 0);
				cs_put(cs, lo, lock - 1);
			}
		}
	}
	return 0;
}

static uint64_t __attribute__((ms_abi)) host_interlocked_increment(uint64_t p)
{
	gate_sites[GS_ILOCK_INC]++;
	uint32_t v;
	if (!p || !prog_rmw_u32(p, 1, &v))
		return 0;
	return v;
}

static uint64_t __attribute__((ms_abi)) host_interlocked_decrement(uint64_t p)
{
	gate_sites[GS_ILOCK_DEC]++;
	uint32_t v;
	if (!p || !prog_rmw_u32(p, -1, &v))
		return 0;
	return v;
}

/* TlsAlloc hands out the next free index, and 0xFFFFFFFF when there is none - the same contract
 * Win32 has, so a program that checks for it is not surprised. */
static uint64_t __attribute__((ms_abi)) host_tls_alloc(void)
{
	for (int i = 0; i < WIN32_TLS_SLOTS; i++)
		if (!win32_tls_used[i]) {
			win32_tls_used[i] = true;
			win32_tls[i] = 0;
			return (uint64_t)i;
		}
	return 0xFFFFFFFFu;
}

static uint64_t __attribute__((ms_abi)) host_tls_get_value(uint64_t idx)
{
	if (idx >= WIN32_TLS_SLOTS || !win32_tls_used[idx]) {
		last_error = 0x57;              /* ERROR_INVALID_PARAMETER */
		return 0;
	}
	return win32_tls[idx];
}

static uint64_t __attribute__((ms_abi)) host_tls_set_value(uint64_t idx, uint64_t val)
{
	if (idx >= WIN32_TLS_SLOTS || !win32_tls_used[idx]) {
		last_error = 0x57;
		return 0;
	}
	win32_tls[idx] = val;
	return 1;
}

/* WaitForSingleObject: there is no scheduler behind this yet, so it says so - WAIT_FAILED and
 * ERROR_NOT_SUPPORTED - rather than returning as if the wait had happened. */
static uint64_t __attribute__((ms_abi)) host_wait_for_single_object(uint64_t h, uint64_t ms)
{
	(void)h;
	(void)ms;
	last_error = WIN32_ERROR_NOT_SUPPORTED;
	return WIN32_WAIT_FAILED;
}

/* Files: a handle table over the VFS. A node index is not a handle a program may keep, so a
 * handle is a slot number with a fixed high word, a slot holds the node and the position, and
 * CloseHandle gives the slot back. Sixteen open files is what the personality offers; the
 * seventeenth call fails with an error instead of quietly reusing someone's slot. */
#define WIN32_FILE_SLOTS 16
#define WIN32_HANDLE_BASE 0x00010000u
#define WIN32_INVALID_HANDLE 0xFFFFFFFFFFFFFFFFull

struct win32_file {
	bool used;
	int node;
	size_t pos;
};
static struct win32_file win32_files[WIN32_FILE_SLOTS];

void win32_files_reset(void)
{
	for (int i = 0; i < WIN32_FILE_SLOTS; i++) {
		win32_files[i].used = false;
		win32_files[i].node = -1;
		win32_files[i].pos = 0;
	}
}

static struct win32_file *file_slot(uint64_t h)
{
	uint32_t idx = (uint32_t)h;
	if (h >> 32 || idx < WIN32_HANDLE_BASE)
		return NULL;
	idx -= WIN32_HANDLE_BASE;
	if (idx >= WIN32_FILE_SLOTS || !win32_files[idx].used)
		return NULL;
	return &win32_files[idx];
}

/* A UTF-16 path to the tree's own ASCII paths. Anything outside ASCII is refused rather than
 * mangled, because a wrong path is worse than a failure that says so. */
static bool win32_path(uint64_t p, char *out, size_t cap)
{
	const uint16_t *w = (const uint16_t *)(uintptr_t)p;
	if (!w || cap < 2)
		return false;
	size_t i = 0;
	for (; w[i]; i++) {
		if (i + 1 >= cap || w[i] > 0x7F)
			return false;
		out[i] = (char)w[i];
	}
	out[i] = 0;
	return i > 0;
}

/* kernel32!CreateFileW(path, access, share, security, disposition, flags, template). The
 * dispositions that matter: 1 CREATE_NEW, 2 CREATE_ALWAYS, 3 OPEN_EXISTING, 4 OPEN_ALWAYS. */
static uint64_t __attribute__((ms_abi)) host_create_file_w(uint64_t path, uint64_t access,
							    uint64_t share, uint64_t sec,
							    uint64_t disposition, uint64_t flags,
							    uint64_t tmpl)
{
	(void)access; (void)share; (void)sec; (void)flags; (void)tmpl;
	char name[128];
	if (!win32_path(path, name, sizeof name))
		return WIN32_INVALID_HANDLE;
	int node = vfs_find(name);
	bool create = disposition == 1 || disposition == 2 || disposition == 4;
	bool made = false;
	if (node < 0) {
		if (!create)
			return WIN32_INVALID_HANDLE;
		/* create it beside its parent, which must exist */
		char dir[128];
		size_t cut = 0;
		for (size_t i = 0; name[i]; i++)
			if (name[i] == '/')
				cut = i;
		for (size_t i = 0; i < cut; i++)
			dir[i] = name[i];
		dir[cut] = 0;
		/* a path directly in the root has no directory part, and the root is still a parent */
		int parent = cut == 0 ? vfs_root() : vfs_find(dir);
		if (parent < 0)
			return WIN32_INVALID_HANDLE;
		node = vfs_create(parent, name + cut + 1);
		if (node < 0)
			return WIN32_INVALID_HANDLE;
		made = true;
	} else if (disposition == 1) {
		return WIN32_INVALID_HANDLE;      /* CREATE_NEW on something that exists */
	}
	for (int i = 0; i < WIN32_FILE_SLOTS; i++)
		if (!win32_files[i].used) {
			win32_files[i].used = true;
			win32_files[i].node = node;
			win32_files[i].pos = 0;
			return WIN32_HANDLE_BASE + (uint32_t)i;
		}
	/* No slot to give: the call fails, so it must not leave the file it made behind. A failed
	 * call that changes the disk is the same fault as a cleanup that destroys what it did not
	 * create, from the other side. */
	if (made)
		vfs_remove(node);
	return WIN32_INVALID_HANDLE;
}

/* ReadFile(handle, buffer, want, *got, overlap): from the handle's position, which moves. */
static uint64_t __attribute__((ms_abi)) host_read_file(uint64_t h, uint64_t buf_va, uint64_t want,
						       uint64_t got_va, uint64_t ovl)
{
	(void)ovl;
	struct win32_file *f = file_slot(h);
	if (!f)
		return 0;
#ifdef HOST_TEST
	size_t n = vfs_read(f->node, f->pos, (void *)(uintptr_t)buf_va, (size_t)want);
	f->pos += n;
	if (got_va)
		*(uint32_t *)(uintptr_t)got_va = (uint32_t)n;
	return 1;
#else
	struct cup *c = cup_current();
	if (!c)
		return 0;
	struct up buf = up_make(buf_va);
	/* The file is read into kernel memory a piece at a time and copied out to the program's
	 * buffer, because the program's buffer is a number here, not an address. */
	uint8_t tmp[512];
	size_t done = 0;
	while (done < (size_t)want) {
		size_t n = (size_t)want - done;
		if (n > sizeof tmp)
			n = sizeof tmp;
		size_t r = vfs_read(f->node, f->pos + done, tmp, n);
		if (!r)
			break;
		if (!up_copy_out(c, up_add(buf, done), tmp, r))
			return 0;
		done += r;
		if (r < n)
			break;
	}
	f->pos += done;
	if (got_va) {
		uint32_t n32 = (uint32_t)done;
		if (!up_copy_out(c, up_make(got_va), &n32, sizeof n32))
			return 0;
	}
	return 1;
#endif
}

static uint64_t __attribute__((ms_abi)) host_write_file(uint64_t h, uint64_t buf_va, uint64_t want,
							uint64_t wrote_va, uint64_t ovl)
{
	(void)ovl;
	struct win32_file *f = file_slot(h);
	if (!f)
		return 0;
#ifdef HOST_TEST
	size_t n = vfs_write(f->node, f->pos, (const void *)(uintptr_t)buf_va, (size_t)want);
	f->pos += n;
	if (wrote_va)
		*(uint32_t *)(uintptr_t)wrote_va = (uint32_t)n;
	return 1;
#else
	struct cup *c = cup_current();
	if (!c)
		return 0;
	struct up buf = up_make(buf_va);
	uint8_t tmp[512];
	size_t done = 0;
	while (done < (size_t)want) {
		size_t n = (size_t)want - done;
		if (n > sizeof tmp)
			n = sizeof tmp;
		if (!up_copy_in(c, tmp, up_add(buf, done), n))
			return 0;
		size_t w = vfs_write(f->node, f->pos + done, tmp, n);
		done += w;
		if (w < n)
			break;
	}
	f->pos += done;
	if (wrote_va) {
		uint32_t n32 = (uint32_t)done;
		if (!up_copy_out(c, up_make(wrote_va), &n32, sizeof n32))
			return 0;
	}
	return 1;
#endif
}

/* SetFilePointer(handle, low, *high, method): 0 from the start, 1 from here, 2 from the end. */
static uint64_t __attribute__((ms_abi)) host_set_file_pointer(uint64_t h, uint64_t low,
							      uint64_t high, uint64_t method)
{
	gate_sites[GS_SETFP]++;
	struct win32_file *f = file_slot(h);
	if (!f)
		return 0xFFFFFFFFu;
	int64_t delta = (int32_t)(uint32_t)low;
	int64_t base = method == 2 ? (int64_t)vfs_size(f->node) : method == 1 ? (int64_t)f->pos : 0;
	int64_t np = base + delta;
	if (np < 0)
		np = 0;
	f->pos = (size_t)np;
	if (high) {
		uint32_t h32 = (uint32_t)(np >> 32);
		if (!img_put_n(high, &h32, sizeof h32))
			return 0xFFFFFFFFu;
	}
	return (uint64_t)(uint32_t)np;
}

/* CloseHandle: a file handle gives its slot back; anything else is refused rather than guessed. */
static uint64_t __attribute__((ms_abi)) host_close_handle(uint64_t h)
{
	struct win32_file *f = file_slot(h);
	if (!f)
		return 0;
	f->used = false;
	f->node = -1;
	f->pos = 0;
	return 1;
}

/* kernel32!lstrlenW(s): the length of a UTF-16 string, and NULL is zero, not a fault.
 *
 * The pointer is the program's, so the string is read through the gate one unit at a time and
 * never followed. PROG_STR_MAX is where this refuses: a string that is not terminated inside it
 * is not a string this kernel will measure, and saying so beats walking off the end of a page
 * into whatever the kernel has mapped next. */
static uint64_t __attribute__((ms_abi)) host_lstrlen_w(uint64_t p)
{
	if (!p)
		return 0;
	for (uint64_t n = 0; n < PROG_STR_MAX; n++) {
		uint16_t ch = 0;
		const uint8_t *q = img_at_n(p + n * 2, sizeof ch);
		if (!q)
			return n;
		memcpy(&ch, q, sizeof ch);
		if (!ch)
			return n;
	}
	return PROG_STR_MAX;
}

/* kernel32!lstrlenA(s): bytes before the NUL, NULL is zero, read through the gate. */
static uint64_t __attribute__((ms_abi)) host_lstrlen_a(uint64_t p)
{
	if (!p)
		return 0;
	for (uint64_t n = 0; n < PROG_STR_MAX; n++) {
		const uint8_t *q = img_at_n(p + n, 1);
		if (!q || !*q)
			return n;
	}
	return PROG_STR_MAX;
}

/* One character of a multibyte string, and how many bytes it took: 1252 is one byte per
 * character, 65001 is UTF-8 up to three. Returns 0 for a sequence UTF-8 does not allow, which
 * the conversion reports as a failure rather than guessing at. */
static uint32_t mb_char(uint64_t cp, const uint8_t *s, size_t left, size_t *used)
{
	*used = 1;
	if (cp != 65001 || s[0] < 0x80)
		return s[0];
	if ((s[0] & 0xE0) == 0xC0 && left >= 2 && (s[1] & 0xC0) == 0x80) {
		*used = 2;
		return ((uint32_t)(s[0] & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
	}
	if ((s[0] & 0xF0) == 0xE0 && left >= 3 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
		*used = 3;
		return ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) |
		       (uint32_t)(s[2] & 0x3F);
	}
	return 0;
}

/* kernel32!MultiByteToWideChar(cp, flags, src, srclen, dst, dstlen). A negative srclen means
 * the string is NUL-terminated and the NUL is part of the count, which is the case the CRT
 * starts with. dst == NULL asks how long the answer would be. */
static uint64_t __attribute__((ms_abi)) host_multi_byte_to_wide(uint64_t cp, uint64_t flags,
							       uint64_t src, uint64_t srclen,
							       uint64_t dst, uint64_t dstlen)
{
	gate_sites[GS_MB2W]++;
	(void)flags;
	uint16_t *out = prog_wide_out;
	size_t cap = (size_t)(uint32_t)dstlen;
	int32_t given = (int32_t)(uint32_t)srclen;
	if (!src)
		return 0;
	bool nul = given < 0;
	/* The caller says how much of the string to look at, so the string is copied in whole and
	 * converted here: no character can straddle a window because nothing is walked in place. */
	size_t got;
	if (nul) {
		got = prog_copy_cstr(src, prog_str_a, PROG_STR_MAX);
		if (got == (size_t)-1)
			return 0;               /* no terminator inside the bound: refused */
	} else {
		size_t want = (size_t)given;
		if (want > PROG_STR_MAX)
			return 0;               /* past the bound: refused by name */
		if (prog_copy_in(src, prog_str_a, want) != want)
			return 0;               /* the program's range ended first */
		got = want;
	}
	const uint8_t *s = prog_str_a;
	size_t limit = nul ? (size_t)-1 : got;
	if (cap > PROG_STR_MAX)
		cap = PROG_STR_MAX;
	size_t i = 0, n = 0;
	while (i < limit && (nul ? s[i] != 0 : true)) {
		size_t used = 1;
		uint32_t ch = mb_char(cp, s + i, limit - i, &used);
		if (cp == 65001 && s[i] >= 0x80 && ch == 0)
			return 0;
		if (out && n < cap)
			out[n] = (uint16_t)ch;
		n++;
		i += used;
	}
	if (nul) {
		if (out && n < cap)
			out[n] = 0;
		n++;
	}
	if (dst) {
		size_t units = n < cap ? n : cap;
		if (units && !img_put_n(dst, prog_wide_out, units * sizeof(uint16_t)))
			return 0;
	}
	return n;
}

/* kernel32!WideCharToMultiByte(cp, flags, src, srclen, dst, dstlen, default, used_default).
 * A character 1252 cannot hold becomes the default character, and *used_default says so. */
static uint64_t __attribute__((ms_abi)) host_wide_char_to_multi_byte(uint64_t cp, uint64_t flags,
								    uint64_t src, uint64_t srclen,
								    uint64_t dst, uint64_t dstlen,
								    uint64_t defchar, uint64_t used_default)
{
	gate_sites[GS_W2MB]++;
	(void)flags;
	uint8_t *out = prog_byte_out;
	size_t cap = (size_t)(uint32_t)dstlen;
	int32_t given = (int32_t)(uint32_t)srclen;
	char fallback = '?';
	if (!src)
		return 0;
	if (defchar) {
		const uint8_t *d = img_at_n(defchar, 1);
		if (!d)
			return 0;
		fallback = (char)d[0];
	}
	bool nul = given < 0;
	/* The same rule as the other direction: the caller's length decides how much is copied,
	 * and the conversion happens entirely in kernel memory. */
	size_t got_units;
	if (nul) {
		got_units = prog_copy_wstr(src, (uint16_t *)(void *)prog_str_a, PROG_STR_MAX);
		if (got_units == (size_t)-1)
			return 0;
	} else {
		size_t want_units = (size_t)given;
		if (want_units > PROG_STR_MAX)
			return 0;
		if (prog_copy_in(src, prog_str_a, want_units * 2) != want_units * 2)
			return 0;
		got_units = want_units;
	}
	const uint16_t *w = (const uint16_t *)(const void *)prog_str_a;
	size_t limit = nul ? (size_t)-1 : got_units;
	if (cap > sizeof prog_byte_out)
		cap = sizeof prog_byte_out;
	size_t i = 0, n = 0;
	int used = 0;
	while (i < limit && (nul ? w[i] != 0 : true)) {
		uint32_t ch = w[i];
		if (cp == 65001 && ch >= 0x80) {
			uint8_t b[3];
			size_t k;
			if (ch < 0x800) {
				b[0] = (uint8_t)(0xC0 | (ch >> 6));
				b[1] = (uint8_t)(0x80 | (ch & 0x3F));
				k = 2;
			} else {
				b[0] = (uint8_t)(0xE0 | (ch >> 12));
				b[1] = (uint8_t)(0x80 | ((ch >> 6) & 0x3F));
				b[2] = (uint8_t)(0x80 | (ch & 0x3F));
				k = 3;
			}
			for (size_t j = 0; j < k; j++)
				if (out && n + j < cap)
					out[n + j] = b[j];
			n += k;
		} else {
			uint8_t b = (uint8_t)ch;
			if (ch > 0xFF) {
				b = (uint8_t)fallback;
				used = 1;
			}
			if (out && n < cap)
				out[n] = b;
			n++;
		}
		i++;
	}
	if (nul) {
		if (out && n < cap)
			out[n] = 0;
		n++;
	}
	if (dst) {
		size_t bytes = n < cap ? n : cap;
		if (bytes && !img_put_n(dst, prog_byte_out, bytes))
			return 0;
	}
	if (used_default) {
		int u = used;
		if (!img_put_n(used_default, &u, sizeof u))
			return 0;
	}
	return n;
}

/* ---- paths, environment and version: what a CRT reads before it does anything else ----
 *
 * The tree's paths are the tree's: the separator is '/', the root is "/", and these report that
 * rather than a "C:\" fiction the VFS could not honour. A program that joins paths with
 * backslashes will build a path the tree does not have, and the call that uses it will say so.
 */

#define WIN32_CWD_MAX 128
#define WIN32_CMD_MAX 160

static char win32_cwd[WIN32_CWD_MAX] = "/";
static char win32_cmdline[WIN32_CMD_MAX] = "";

/* The environment is fixed and small. Windows names are case-insensitive, and these are the
 * ones a CRT and an installer ask for first. */
static const struct win32_env_var {
	const char *name;
	const char *value;
} win32_env[] = {
	{ "TEMP", "/Temp" },
	{ "TMP", "/Temp" },
	{ "windir", "/Windows" },
	{ "SystemRoot", "/Windows" },
	{ "PATH", "/" },
	{ "HOME", "/Home" },
};

#define WIN32_ENV_COUNT (sizeof(win32_env) / sizeof(win32_env[0]))

/* The current directory, the command line and the last error belong to a run, not to the
 * system: one program cannot inherit another's. */
void win32_paths_reset(void)
{
	win32_cwd[0] = '/';
	win32_cwd[1] = 0;
	win32_cmdline[0] = 0;
}

/* An ANSI string from the program's memory, refused rather than truncated when it does not
 * fit. */
/* A program's string, copied into the kernel one byte at a time through the gate: the pointer is
 * a number in that Cup's address space, never an address this code may follow. */
static bool ascii_copy(uint64_t p, char *out, size_t cap)
{
	if (!p || cap < 2)
		return false;
	size_t i = 0;
	for (; i + 1 < cap; i++) {
		const uint8_t *q = img_at_n(p + i, 1);
		if (!q)
			return false;
		out[i] = (char)*q;
		if (!*q)
			return true;
	}
	out[i] = 0;
	return true;
}

/* Copy a string out the way Windows does: the length when it fits, the size it needs
 * including the NUL when it does not. */
static uint64_t copy_out(uint64_t dst, uint64_t cap, const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	if (!dst || cap == 0)
		return n + 1;
	if (cap < n + 1)
		return n + 1;
	return img_put_n(dst, s, n + 1) ? n : n + 1;
}

/* A path resolved against the current directory, with "." and ".." taken out. */
static bool resolve_path(const char *name, char *out, size_t cap)
{
	if (!name || !name[0] || cap < 2)
		return false;
	size_t o = 0;
	if (name[0] != '/') {
		size_t n = 0;
		while (win32_cwd[n])
			n++;
		if (n + 2 > cap)
			return false;
		for (size_t i = 0; i < n; i++)
			out[i] = win32_cwd[i];
		o = n;
		if (o == 0 || out[o - 1] != '/')
			out[o++] = '/';
	}
	const char *p = name;
	while (*p == '/')
		p++;
	while (*p) {
		const char *seg = p;
		size_t sl = 0;
		while (p[sl] && p[sl] != '/')
			sl++;
		if (sl == 1 && seg[0] == '.') {
			/* stay where we are */
		} else if (sl == 2 && seg[0] == '.' && seg[1] == '.') {
			while (o > 1 && out[o - 1] != '/')
				o--;
			if (o > 1)
				o--;
			if (o == 0) {
				out[0] = '/';
				o = 1;
			}
		} else if (sl > 0) {
			if (o + 1 + sl + 1 > cap)
				return false;
			if (o == 0 || out[o - 1] != '/')
				out[o++] = '/';
			for (size_t i = 0; i < sl; i++)
				out[o++] = seg[i];
		}
		p = seg + sl;
		while (*p == '/')
			p++;
	}
	if (o == 0) {
		if (cap < 2)
			return false;
		out[o++] = '/';
	}
	out[o] = 0;
	return true;
}

static const char *env_lookup(const char *name)
{
	for (unsigned i = 0; i < WIN32_ENV_COUNT; i++) {
		const char *a = win32_env[i].name, *b = name;
		while (*a && *b) {
			char ca = *a, cb = *b;
			if (ca >= 'A' && ca <= 'Z')
				ca = (char)(ca - 'A' + 'a');
			if (cb >= 'A' && cb <= 'Z')
				cb = (char)(cb - 'A' + 'a');
			if (ca != cb)
				break;
			a++;
			b++;
		}
		if (!*a && !*b)
			return win32_env[i].value;
	}
	return NULL;
}

/* kernel32!GetCurrentDirectoryA(buf, cap) */
static uint64_t __attribute__((ms_abi)) host_get_current_directory(uint64_t buf, uint64_t cap)
{
	return copy_out(buf, cap, win32_cwd);
}

/* kernel32!SetCurrentDirectoryA(path): only a directory the tree actually has. */
static uint64_t __attribute__((ms_abi)) host_set_current_directory(uint64_t path)
{
	char raw[WIN32_CWD_MAX], full[WIN32_CWD_MAX];
	if (!ascii_copy(path, raw, sizeof raw) || !resolve_path(raw, full, sizeof full))
		return 0;
	int n = vfs_find(full);
	if (n < 0 || !vfs_is_dir(n)) {
		last_error = 3;                 /* ERROR_PATH_NOT_FOUND */
		return 0;
	}
	size_t i = 0;
	for (; full[i] && i + 1 < sizeof win32_cwd; i++)
		win32_cwd[i] = full[i];
	win32_cwd[i] = 0;
	return 1;
}

/* kernel32!GetFullPathNameA(name, cap, buf, filepart) */
static uint64_t __attribute__((ms_abi)) host_get_full_path_name(uint64_t name, uint64_t cap,
								 uint64_t buf, uint64_t filepart)
{
	char raw[WIN32_CWD_MAX], full[WIN32_CWD_MAX];
	if (!ascii_copy(name, raw, sizeof raw) || !resolve_path(raw, full, sizeof full))
		return 0;
	size_t n = 0;
	while (full[n])
		n++;
	if (filepart) {
		size_t at = 0;
		for (size_t i = 0; i < n; i++)
			if (full[i] == '/')
				at = i + 1;
		{
			uint64_t fv = buf + at;
			img_put_n(filepart, &fv, sizeof fv);
		}
	}
	if (!buf || cap < n + 1)
		return n + 1;
	return img_put_n(buf, full, n + 1) ? n : n + 1;
}

/* kernel32!GetFileAttributesA(path): directory, or a file (the archive bit, as Windows sets
 * it on everything it writes), or INVALID_FILE_ATTRIBUTES with the error that says why. */
static uint64_t __attribute__((ms_abi)) host_get_file_attributes(uint64_t path)
{
	char raw[WIN32_CWD_MAX], full[WIN32_CWD_MAX];
	if (!ascii_copy(path, raw, sizeof raw) || !resolve_path(raw, full, sizeof full)) {
		last_error = 2;                 /* ERROR_FILE_NOT_FOUND */
		return 0xFFFFFFFFu;
	}
	int n = vfs_find(full);
	if (n < 0) {
		last_error = 2;
		return 0xFFFFFFFFu;
	}
	return vfs_is_dir(n) ? 0x10u : 0x20u;
}

/* kernel32!GetEnvironmentVariableA(name, buf, cap) */
static uint64_t __attribute__((ms_abi)) host_get_environment_variable(uint64_t name, uint64_t buf,
								      uint64_t cap)
{
	char key[64];
	if (!ascii_copy(name, key, sizeof key))
		return 0;
	const char *v = env_lookup(key);
	if (!v) {
		last_error = 203;               /* ERROR_ENVVAR_NOT_FOUND */
		return 0;
	}
	return copy_out(buf, cap, v);
}

/* kernel32!ExpandEnvironmentStringsA(src, dst, cap): %NAME% replaced, an unknown name left
 * alone the way Windows leaves it. */
static uint64_t __attribute__((ms_abi)) host_expand_environment_strings(uint64_t src, uint64_t dst,
									uint64_t cap)
{
	char in[WIN32_CMD_MAX], out[256];
	if (!ascii_copy(src, in, sizeof in))
		return 0;
	size_t o = 0;
	for (size_t i = 0; in[i];) {
		if (in[i] == '%') {
			size_t j = i + 1;
			while (in[j] && in[j] != '%')
				j++;
			if (in[j] == '%' && j > i + 1) {
				char key[64];
				size_t kl = j - i - 1;
				if (kl < sizeof key) {
					for (size_t k = 0; k < kl; k++)
						key[k] = in[i + 1 + k];
					key[kl] = 0;
					const char *v = env_lookup(key);
					if (v) {
						for (size_t k = 0; v[k]; k++) {
							if (o + 2 > sizeof out)
								return 0;
							out[o++] = v[k];
						}
						i = j + 1;
						continue;
					}
				}
			}
		}
		if (o + 2 > sizeof out)
			return 0;
		out[o++] = in[i++];
	}
	out[o] = 0;
	/* Windows counts the terminating null in what this call returns, unlike the calls that
	 * hand back a length of characters */
	uint64_t need = (uint64_t)o + 1;
	if (!dst || cap < need)
		return need;
	img_put_n(dst, out, o + 1);
	return need;
}

/* kernel32!GetTempPathA(buf, cap): the trailing separator is part of the answer. */
static uint64_t __attribute__((ms_abi)) host_get_temp_path(uint64_t buf, uint64_t cap)
{
	return copy_out(buf, cap, "/Temp/");
}

/* kernel32!GetWindowsDirectoryA(buf, cap) */
static uint64_t __attribute__((ms_abi)) host_get_windows_directory(uint64_t buf, uint64_t cap)
{
	return copy_out(buf, cap, "/Windows");
}

/* The line a program was started with. It belongs to the run, not to the system: the shell hands
 * over the rest of the line it was typed on, and win32_paths_reset() clears it, so a program can
 * never inherit the line another program was given.
 *
 * It is kept in two places because the ring-3 start clears the run's state after the shell has
 * already said what the line is: win32_cmdline_next holds it until the new run begins, and
 * win32_cmdline_begin() is what the loader calls once the reset is behind it. A program that is
 * started with no line gets an empty one, because the next run clears the pending copy too. */
static char win32_cmdline_next[WIN32_CMD_MAX] = "";

static void copy_cmdline(char *dst, const char *src)
{
	size_t i = 0;
	if (!src)
		src = "";
	while (src[i] && i + 1 < WIN32_CMD_MAX) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = '\0';
}

void win32_set_cmdline(const char *line)
{
	copy_cmdline(win32_cmdline_next, line);
	copy_cmdline(win32_cmdline, line);
}

/* Called by the loader once the run's state has been reset: the line the shell named before the
 * start is the line this run sees, and it is not offered to a second run. */
void win32_cmdline_begin(void)
{
	copy_cmdline(win32_cmdline, win32_cmdline_next);
	copy_cmdline(win32_cmdline_next, "");
}

/* kernel32!GetCommandLineA(): the command line this run was given, which is empty until the
 * loader has one to give. An empty string is the truth here, not a made-up program name. */
static uint64_t __attribute__((ms_abi)) host_get_command_line_a(void)
{
#ifdef HOST_TEST
	return (uint64_t)(uintptr_t)win32_cmdline;
#else
	struct cup *c = cup_current();
	if (!c)
		return 0;
	if (!c->cmdline_a) {
		size_t n = 0;
		while (win32_cmdline[n])
			n++;
		c->cmdline_a = cup_scratch_put(c, win32_cmdline, n + 1, 1);
	}
	return c->cmdline_a;
#endif
}

/* kernel32!GetVersion(): the same table, packed the way Windows packs it, so a program that
 * asks both ways gets one answer. */
static uint64_t __attribute__((ms_abi)) host_get_version(void)
{
	const struct nt_version *v = ntv_current();
	return ((uint64_t)v->build << 16) | ((uint64_t)v->minor << 8) | (uint64_t)v->major;
}

/* kernel32!GetVersionExA(info): the same version the personality reports everywhere else, out
 * of the one table in ntver.c. */
static uint64_t __attribute__((ms_abi)) host_get_version_ex(uint64_t info)
{
	gate_sites[GS_VEREX]++;
	if (!info)
		return 0;
	/* The structure is filled here and written to the program once: the program's address is a
	 * number to be translated, not an address to be written through. */
	const struct nt_version *v = ntv_current();
	const uint8_t *sz = img_at_n(info, sizeof(uint32_t));
	if (!sz)
		return 0;
	uint32_t size = (uint32_t)(sz[0] | (sz[1] << 8) | (sz[2] << 16) | ((uint32_t)sz[3] << 24));
	uint8_t out[20 + 128];
	memset(out, 0, sizeof out);
	uint32_t w[5] = { size, v->major, v->minor, v->build, NTV_PLATFORM_NT };
	memcpy(out, w, sizeof w);
	uint32_t room = size > 20 ? size - 20 : 0;
	if (room > 128)
		room = 128;
	uint32_t i = 0;
	for (; v->csd[i] && i + 1 < room; i++)
		out[20 + i] = (uint8_t)v->csd[i];
	if (room)
		out[20 + i] = 0;
	if (!img_put_n(info, out, (size_t)(20 + (room ? i + 1 : 0))))
		return 0;
	return 1;
}

/* The ordinal compare CompareStringA/W answer with: 1 less, 2 equal, 3 greater. The two
 * variants read the caller's bytes or units directly - a 2 KiB scratch array on this stack
 * faulted the test bed, whose program stack lives in its own arena, so nothing here is copied. */
/* The same comparison over bytes, which is what CompareStringA compares. */
static uint64_t compare_ordinal_a(const uint8_t *a, int32_t ca, const uint8_t *b, int32_t cb,
				  bool fold)
{
	size_t i = 0;
	for (;;) {
		bool end_a = ca >= 0 ? (int32_t)i >= ca : a[i] == 0;
		bool end_b = cb >= 0 ? (int32_t)i >= cb : b[i] == 0;
		if (end_a && end_b)
			return 2;
		if (end_a)
			return 1;
		if (end_b)
			return 3;
		uint32_t x = a[i], y = b[i];
		if (fold) {
			if (x >= 'A' && x <= 'Z')
				x += 32;
			if (y >= 'A' && y <= 'Z')
				y += 32;
		}
		if (x != y)
			return x < y ? 1 : 3;
		i++;
	}
}

/* kernel32!CompareStringA(lcid, flags, a, ca, b, cb) */
static uint64_t __attribute__((ms_abi)) host_compare_string_a(uint64_t lcid, uint64_t flags,
							      uint64_t a, uint64_t ca,
							      uint64_t b, uint64_t cb)
{
	gate_sites[GS_CMP_A]++;
	(void)lcid;
	int32_t n1 = (int32_t)(uint32_t)ca, n2 = (int32_t)(uint32_t)cb;
	size_t want1 = n1 >= 0 ? (size_t)n1 + 1 : PROG_STR_MAX;
	size_t want2 = n2 >= 0 ? (size_t)n2 + 1 : PROG_STR_MAX;
	if (want1 > PROG_STR_MAX || want2 > PROG_STR_MAX)
		return 0;
	uint8_t *s1 = cmp_a1, *s2 = cmp_a2;
	memset(s1, 0, PROG_STR_MAX);
	memset(s2, 0, PROG_STR_MAX);
	if (prog_copy_in(a, s1, want1) == 0 || prog_copy_in(b, s2, want2) == 0)
		return 0;
	return compare_ordinal_a(s1, n1, s2, n2, (flags & 1u) != 0);   /* NORM_IGNORECASE */
}

/* kernel32!CompareStringW(lcid, flags, a, ca, b, cb) */
static uint64_t __attribute__((ms_abi)) host_compare_string_w(uint64_t lcid, uint64_t flags,
							      uint64_t a, uint64_t ca,
							      uint64_t b, uint64_t cb)
{
	gate_sites[GS_CMP_W]++;
	(void)lcid;
	int32_t n1 = (int32_t)(uint32_t)ca, n2 = (int32_t)(uint32_t)cb;
	size_t want1 = n1 >= 0 ? ((size_t)n1 + 1) * 2 : PROG_STR_MAX;
	size_t want2 = n2 >= 0 ? ((size_t)n2 + 1) * 2 : PROG_STR_MAX;
	if (want1 > PROG_STR_MAX || want2 > PROG_STR_MAX)
		return 0;
	memset(prog_str_a, 0, PROG_STR_MAX);
	memset(cmp_a2, 0, PROG_STR_MAX);
	if (prog_copy_in(a, prog_str_a, want1) == 0 || prog_copy_in(b, cmp_a2, want2) == 0)
		return 0;
	const uint16_t *s1 = (const uint16_t *)(const void *)prog_str_a;
	const uint16_t *s2 = (const uint16_t *)(const void *)cmp_a2;
	/* UTF-16 units compared one at a time, without copying them anywhere */
	{
		size_t i = 0;
		bool fold = (flags & 1u) != 0;
		for (;;) {
			bool end_a = n1 >= 0 ? (int32_t)i >= n1 : s1[i] == 0;
			bool end_b = n2 >= 0 ? (int32_t)i >= n2 : s2[i] == 0;
			if (end_a && end_b)
				return 2;
			if (end_a)
				return 1;
			if (end_b)
				return 3;
			uint32_t x = s1[i], y = s2[i];
			if (fold) {
				if (x >= 'A' && x <= 'Z')
					x += 32;
				if (y >= 'A' && y <= 'Z')
					y += 32;
			}
			if (x != y)
				return x < y ? 1 : 3;
			i++;
		}
	}
}

/* The code page and the locale are stated, not guessed: 1252 and en-US, which is what the
 * programs that ask are written for. */
static uint64_t __attribute__((ms_abi)) host_get_acp(void)
{
	return 1252;
}

static uint64_t __attribute__((ms_abi)) host_get_system_default_lcid(void)
{
	return 0x0409;
}

/* The pseudo-handles are the two numbers Windows documents, not handles this machine has to
 * invent: (HANDLE)-1 for the process and (HANDLE)-2 for the thread, and every call that takes one
 * treats it as "me". A program that compares what it got with what it was told is the same
 * program on Windows. */
static uint64_t __attribute__((ms_abi)) host_get_current_process(void)
{
	return 0xFFFFFFFFFFFFFFFFULL;
}

static uint64_t __attribute__((ms_abi)) host_get_current_thread(void)
{
	return 0xFFFFFFFFFFFFFFFEULL;
}

/* 437 is the OEM code page of an en-US XP machine and 1252 its ANSI one, which host_get_acp
 * already states; the console is the OEM one, so its input and output code pages are 437. */
static uint64_t __attribute__((ms_abi)) host_get_oem_cp(void)
{
	return 437;
}

/* Nothing here debugs a program, so the answer is the true one rather than a cheerful yes. */
static uint64_t __attribute__((ms_abi)) host_is_debugger_present(void)
{
	return 0;
}

/* The UI language and the thread locale follow the one locale this machine states (0x0409), so
 * they are the same answer as host_get_system_default_lcid and host_get_user_default_lcid. */
static uint64_t __attribute__((ms_abi)) host_get_user_ui_language(void)
{
	return 0x0409;
}

static uint64_t __attribute__((ms_abi)) host_get_user_default_lang_id(void)
{
	return 0x0409;
}

static uint64_t __attribute__((ms_abi)) host_get_system_default_lang_id(void)
{
	return 0x0409;
}

static uint64_t __attribute__((ms_abi)) host_get_thread_locale(void)
{
	return 0x0409;
}

/* MulDiv, with the rounding Windows documents: the product is formed in 64 bits, the division
 * rounds half away from zero, and an overflow or a zero divisor answers -1 rather than a wrong
 * number. The 32-bit arguments arrive as the low halves of the registers, sign-extended here
 * because the product must be the signed one the program meant. */
static uint64_t __attribute__((ms_abi)) host_mul_div(uint64_t a, uint64_t b, uint64_t c)
{
	int64_t n = (int64_t)(int32_t)(uint32_t)a;
	int64_t m = (int64_t)(int32_t)(uint32_t)b;
	int64_t d = (int64_t)(int32_t)(uint32_t)c;
	/* the answer is a 32-bit int in eax, so it leaves zero-extended: -1 is 0xFFFFFFFF */
	if (d == 0)
		return 0xFFFFFFFFULL;
	int64_t product;
	if (__builtin_mul_overflow(n, m, &product))
		return 0xFFFFFFFFULL;
	int64_t q = product / d;
	int64_t r = product % d;
	uint64_t ar = (uint64_t)(r < 0 ? -r : r);
	uint64_t ad = (uint64_t)(d < 0 ? -d : d);
	if (r != 0 && ar * 2 >= ad)
		q += (q >= 0) ? 1 : -1;
	if (q > 0x7FFFFFFFLL || q < -0x80000000LL)
		return 0xFFFFFFFFULL;
	return (uint64_t)(uint32_t)q;
}

static uint64_t __attribute__((ms_abi)) host_get_user_default_lcid(void)
{
	return 0x0409;
}

/* One thread and one process exist, so both ids are 1 and say so. */
static uint64_t __attribute__((ms_abi)) host_get_current_thread_id(void)
{
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_get_current_process_id(void)
{
	return 1;
}

/* kernel32!GetModuleHandleW(name): the program itself when the name is NULL, and the same
 * handle for its own module name, which is all a program of this size asks for. */
static uint64_t __attribute__((ms_abi)) host_get_module_handle(uint64_t name)
{
	char n[80];
	wide_at(name, n, sizeof(n));
	if (!n[0])
		return loaded_base;
	return loaded_base;
}

/* user32!MessageBoxA(hwnd, text, caption, type): the ANSI twin of MessageBoxW */
static uint64_t __attribute__((ms_abi)) host_message_box_a(uint64_t hwnd, uint64_t text, uint64_t caption, uint64_t type)
{
	char t[160], c[80];
	(void)hwnd;
	(void)type;
	size_t i = 0;
	if (text >= loaded_base) {
		uint64_t off = text - loaded_base;
		while (off < loaded_size && i + 1 < sizeof(t) && loaded_image[off]) {
			t[i++] = (char)loaded_image[off++];
		}
	}
	t[i] = '\0';
	i = 0;
	if (caption >= loaded_base) {
		uint64_t off = caption - loaded_base;
		while (off < loaded_size && i + 1 < sizeof(c) && loaded_image[off])
			c[i++] = (char)loaded_image[off++];
	}
	c[i] = '\0';
	if (app_dialog(c[0] ? c : "Program", t[0] ? t : "(empty)"))
		current->windows++;
	return 1;
}

/* kernel32!OutputDebugStringW(text): the program's log line, into the kernel's log */
static uint64_t __attribute__((ms_abi)) host_output_debug_string(uint64_t text)
{
	char t[200];
	wide_at(text, t, sizeof(t));
	if (t[0]) {
#ifdef HOST_TEST
		fprintf(stderr, "[exe] %s\n", t);
#else
		kprintf("[exe] %s\n", t);
#endif
	}
	return 0;
}

/* kernel32!ExitProcess(code): the program is done, and the run returns to the test bed. */
static uint64_t __attribute__((ms_abi)) host_exit_process(uint64_t code)
{
	current->exit_code = (int)code;
	current->ran = true;
	if (!in_run) {            /* called from a window procedure after the entry returned */
		quit_posted = true;
		return 0;
	}
	longjmp(back_to_runner, 1);
	return 0;
}

/* Every import the test bed can bind, in one table: the shell's `peimports` command reads the
 * same table, so what it reports and what a run binds cannot drift apart. */
struct win32_binding {
	const char *dll;
	const char *name;
	uint64_t (*fn)(void);
	const char *note;
	/* 0: integer arguments only. 1: the Windows OpenGL convention, where the float arguments
	 * arrive in xmm0-xmm3 and have to be spilled before the call - see kernel/gpu/glapi.h. */
	uint8_t abi;
};

#define MSABI_CAST(f) ((uint64_t(*)(void))(uintptr_t)(f))

/* ---- the GDI calls a text editor uses ----------------------------------------------------------
 * Text goes through the same 8x16 font the console draws with, and shapes are one-pixel frames and
 * solid fills. Colour comes from SetTextColor and SetBkColor; there is no font selection, no
 * clipping region of the program's own, and no bitmap drawing. */
static uint64_t __attribute__((ms_abi)) host_begin_paint(uint64_t hwnd, uint64_t ps)
{
	uint8_t *p = img_at(ps);
	struct win32_window *bw_ = win_by_hwnd(hwnd);
	if (p && bw_ && bw_->back) {
		/* a ring-3 program paints into its window's retained pixels */
		for (int i = 0; i < bw_->bw * bw_->bh; i++)
			bw_->back[i] = gui_rgb(0xFF, 0xFF, 0xFF);
		paint_surface = &bw_->bsurf;
		paint_ox = 0;
		paint_oy = 0;
		paint_w = bw_->bw;
		paint_h = bw_->bh - (bw_->menu >= 0 ? WIN32_MENU_H : 0);
		paint_in = true;
		gdi_text_colour = gui_rgb(0x20, 0x20, 0x20);
		gdi_bk_colour = gui_rgb(0xFF, 0xFF, 0xFF);
		if (current)
			current->paints++;
		dbg_paints++;
	}
	if (!p || !paint_in)
		return 0;
	uint8_t ps_out[72];                      /* PAINTSTRUCT */
	memset(ps_out, 0, sizeof ps_out);
	uint64_t hdc = 1;
	memcpy(ps_out + 0, &hdc, 8);             /* hdc */
	int32_t rc[4] = { 0, 0, paint_w, paint_h };
	memcpy(ps_out + 40, rc, sizeof(rc));     /* rcPaint, in client coordinates */
	if (!img_put_n(ps, ps_out, sizeof ps_out))
		return 0;
	return hdc;
}

static uint64_t __attribute__((ms_abi)) host_end_paint(uint64_t hwnd, uint64_t ps)
{
	struct win32_window *ew = win_by_hwnd(hwnd);
	if (ew && ew->back) {
		paint_in = false;
		paint_surface = NULL;
	}
	(void)ps;
	return 1;
}

/* The client rect of one window, worked out from that window and nothing else. The paint globals
 * are the last surface painted, which is not the same thing as the window a program is asking
 * about, and a program that lays itself out against the wrong one puts its text where the user
 * cannot see it. A handle this layer does not know answers zeros: a plausible number is worse than
 * none, because the program goes on to trust it. */
static bool client_rect_of(uint64_t hwnd, int32_t r[4])
{
	struct win32_window *w = win_by_hwnd(hwnd);
	if (!w) {
		r[0] = r[1] = r[2] = r[3] = 0;
		return false;
	}
	int cw = w->cw, ch = w->ch;
	if (cw < 1 || ch < 1) {
		/* Nothing has painted this window yet, so there is no measured client here. Answering
		 * zero is a lie a program then lays itself out from; the rectangle the window manager
		 * has laid the window out to is the honest answer, and it is the one it will paint
		 * into. */
		int tx = 0, ty = 0;
		struct wm_window *ww = wm_find(w->win);
		if (ww) {
			wm_content_rect(ww, &tx, &ty, &cw, &ch);
		}
	}
	int bottom = ch - (w->menu >= 0 ? WIN32_MENU_H : 0);
	r[0] = 0;
	r[1] = 0;
	r[2] = cw < 0 ? 0 : cw;
	r[3] = bottom < 0 ? 0 : bottom;
	return true;
}

static uint64_t __attribute__((ms_abi)) host_get_client_rect(uint64_t hwnd, uint64_t rc)
{
	uint8_t *p = img_at(rc);
	if (!p)
		return 0;
	int32_t r[4];
	if (!client_rect_of(hwnd, r)) {
		kprintf("[warn] win32: GetClientRect asked about a window this layer does not "
			"know: %#llx\n", (unsigned long long)hwnd);
	}
	if (!img_put_n(rc, r, sizeof(r)))
		return 0;
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_text_out(uint64_t hdc, uint64_t x, uint64_t y,
						      uint64_t text, uint64_t len)
{
	if (!paint_in || !paint_surface || hdc != 1)
		return 0;
	/* exactly the characters the program asked for: a text field's buffer is not NUL-terminated
	 * at the end of a line, and drawing past the count is how a line shows the rest of the file */
	char t[512];
	size_t cap = sizeof(t) - 1;
	size_t want = len < cap ? (size_t)len : cap;
	size_t got = 0;
	for (; got < want; got++) {
		uint8_t *q = img_at_n(text + got * 2, 2);
		if (!q)
			break;
		unsigned lo = q[0], hi = q[1];
		unsigned ch = lo | (hi << 8);
		if (ch == 0)
			break;
		t[got] = (char)(ch < 0x80 ? ch : '?');
	}
	t[got] = '\0';
	int drawn = gui_text(paint_surface, paint_ox + (int)(int32_t)x, paint_oy + (int)(int32_t)y,
			     t, got, gdi_text_colour, GUI_TRANSPARENT);
	if (current)
		current->glyphs += (uint32_t)drawn;
	dbg_glyphs += (uint32_t)drawn;
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_rectangle(uint64_t hdc, uint64_t l, uint64_t t,
						       uint64_t r, uint64_t b)
{
	if (!paint_in || !paint_surface || hdc != 1)
		return 0;
	int x0 = paint_ox + (int)(int32_t)l, y0 = paint_oy + (int)(int32_t)t;
	int x1 = paint_ox + (int)(int32_t)r, y1 = paint_oy + (int)(int32_t)b;
	gui_frame(paint_surface, x0, y0, x1 - x0, y1 - y0, gdi_text_colour);
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_fill_rect(uint64_t hdc, uint64_t rc, uint64_t brush)
{
	if (!paint_in || !paint_surface || hdc != 1)
		return 0;
	uint8_t *p = img_at(rc);
	if (!p)
		return 0;
	int32_t r[4];
	memcpy(r, p, sizeof(r));
	/* a brush handle in this personality is the colour it was made from */
	gui_fill_rect(paint_surface, paint_ox + r[0], paint_oy + r[1], r[2] - r[0], r[3] - r[1],
		      gdi_rgb_from_colorref((uint32_t)brush));
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_create_solid_brush(uint64_t colour)
{
	return colour & 0x00FFFFFF;
}

static uint64_t __attribute__((ms_abi)) host_delete_object(uint64_t obj)
{
	(void)obj;
	return 1;
}

/* ---- the pixel-format path ------------------------------------------------------------------
 * Every Windows OpenGL program walks this before it can have a context: ChoosePixelFormat with a
 * PIXELFORMATDESCRIPTOR, SetPixelFormat on the window, then wglCreateContext. There is exactly one
 * format here, RGBA with 32 colour bits and a 24-bit depth buffer, which is what the rasteriser
 * and the window layer can actually give a program. DescribePixelFormat writes the descriptor
 * back into the program's own memory, through img_at, so a ring-3 program gets a pointer it can
 * read and nothing outside its arena is touched. */
#define PFD_BYTES 40
#define PFD_DRAW_TO_WINDOW 0x00000004u
#define PFD_SUPPORT_OPENGL 0x00000020u
#define PFD_DOUBLEBUFFER   0x00000001u

static void pfd_put(uint8_t *p, unsigned off, uint32_t v, unsigned bytes)
{
	for (unsigned i = 0; i < bytes; i++)
		p[off + i] = (uint8_t)(v >> (8 * i));
}

static void pfd_fill(uint8_t *p, unsigned n)
{
	unsigned cap = n < PFD_BYTES ? n : PFD_BYTES;
	memset(p, 0, cap);
	pfd_put(p, 0, PFD_BYTES, 2);                 /* nSize */
	pfd_put(p, 2, 1, 2);                         /* nVersion */
	pfd_put(p, 4, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, 4);
	pfd_put(p, 9, 32, 1);                        /* cColorBits */
	pfd_put(p, 10, 8, 1);                        /* cRedBits */
	pfd_put(p, 11, 16, 1);                       /* cRedShift */
	pfd_put(p, 12, 8, 1);                        /* cGreenBits */
	pfd_put(p, 13, 8, 1);                        /* cGreenShift */
	pfd_put(p, 14, 8, 1);                        /* cBlueBits */
	pfd_put(p, 23, 24, 1);                       /* cDepthBits */
}

static uint64_t __attribute__((ms_abi)) host_choose_pixel_format(uint64_t hdc, uint64_t pfd)
{
	(void)hdc;
	if (!pfd)
		return 0;
	/* the descriptor is read, not written: a program that passes a bad pointer gets 0 */
	uint8_t *p = img_at(pfd);
	if (!p)
		return 0;
	uint32_t flags = (uint32_t)p[4] | ((uint32_t)p[5] << 8) | ((uint32_t)p[6] << 16) |
			 ((uint32_t)p[7] << 24);
	uint16_t nsize = (uint16_t)(p[0] | (p[1] << 8));
	if (nsize < PFD_BYTES)
		return 0;
	if (!(flags & PFD_SUPPORT_OPENGL))
		return 0;                    /* a program that does not ask for GL gets no format */
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_set_pixel_format(uint64_t hdc, uint64_t format,
							     uint64_t pfd)
{
	(void)hdc;
	(void)pfd;
	return format == 1 ? 1 : 0;
}

static uint64_t __attribute__((ms_abi)) host_describe_pixel_format(uint64_t hdc, uint64_t format,
								  uint64_t nbytes, uint64_t pfd)
{
	(void)hdc;
	if (format != 1 || !pfd || nbytes < PFD_BYTES)
		return 0;
	uint8_t *p = img_at(pfd);
	if (!p)
		return 0;
	pfd_fill(p, (unsigned)nbytes);
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_set_text_colour(uint64_t hdc, uint64_t colour)
{
	(void)hdc;
	uint32_t old = gdi_text_colour;
	gdi_text_colour = gdi_rgb_from_colorref((uint32_t)colour);
	return old;
}

static uint64_t __attribute__((ms_abi)) host_set_bk_colour(uint64_t hdc, uint64_t colour)
{
	(void)hdc;
	uint32_t old = gdi_bk_colour;
	gdi_bk_colour = gdi_rgb_from_colorref((uint32_t)colour);
	return old;
}

/* user32!CreateMenu() -> a menu handle. */
static uint64_t __attribute__((ms_abi)) host_create_menu(void)
{
	for (unsigned i = 0; i < WIN32_MENUS; i++) {
		if (!wmenus[i].used) {
			memset(&wmenus[i], 0, sizeof(wmenus[i]));
			wmenus[i].used = true;
			return 0x200 + i;
		}
	}
	return 0;
}

/* user32!AppendMenuW(menu, flags, id, text): one item on the bar. */
static uint64_t __attribute__((ms_abi)) host_append_menu(uint64_t menu, uint64_t flags,
							 uint64_t id, uint64_t text)
{
	(void)flags;
	struct win32_menu *m = menu_at(menu);
	if (!m || m->count >= WIN32_MENU_ITEMS)
		return 0;
	wide_at(text, m->label[m->count], sizeof(m->label[0]));
	if (!m->label[m->count][0])
		return 0;
	m->id[m->count] = (uint32_t)id;
	m->count++;
	return 1;
}

/* user32!SetMenu(hwnd, menu): put that bar on that window. */
static uint64_t __attribute__((ms_abi)) host_set_menu(uint64_t hwnd, uint64_t menu)
{
	struct win32_window *sw = win_by_hwnd(hwnd);
	struct win32_menu *m = menu_at(menu);
	if (!sw || !m)
		return 0;
	sw->menu = (int)(m - wmenus);
	return 1;
}

static uint64_t __attribute__((ms_abi)) host_invalidate_rect(uint64_t hwnd, uint64_t rc,
							     uint64_t erase)
{
	(void)rc;
	(void)erase;
	queue_paint(win_by_hwnd(hwnd));
	return 1;                                /* the desktop repaints every window on its next frame */
}

/* ---------- the console: the whole screen, owned by one program ---------- */
/*
 * A text-mode program owns the screen and the keyboard, which is a different thing from a window.
 * The kernel's console object (gui/sparkgui.c) is the one owner and it is the same object the
 * Spark call gui.console reaches; these bindings are only the Windows names for it, so a program
 * written for Windows and a program written for Emberix end up in the same console, with the same
 * one-owner rule and the same Ctrl+Alt+F10 way out.
 *
 * Text is ASCII: a unit outside printable ASCII becomes '?', which is the same stance the paths
 * take - a mangled character is worse than one that says it could not be carried.
 */
#ifdef HOST_TEST
/* The test bed has no Cup, no console object and no GUI table: the console is a kernel thing, so
 * every one of these answers the way a machine with no console would. */
static uint64_t __attribute__((ms_abi)) host_alloc_console(void) { return 0; }
static uint64_t __attribute__((ms_abi)) host_get_std_handle(uint64_t kind)
{
	(void)kind;
	return 0;
}
static uint64_t __attribute__((ms_abi)) host_write_console_w(uint64_t h, uint64_t text,
							     uint64_t chars, uint64_t wrote,
							     uint64_t reserved)
{
	(void)h; (void)text; (void)chars; (void)reserved;
	if (wrote)
		*(uint32_t *)(uintptr_t)wrote = 0;
	return 0;
}
static uint64_t __attribute__((ms_abi)) host_read_console_input_w(uint64_t h, uint64_t recs,
								  uint64_t count, uint64_t read,
								  uint64_t reserved)
{
	(void)h; (void)recs; (void)count; (void)reserved;
	if (read)
		*(uint32_t *)(uintptr_t)read = 0;
	return 0;
}
static uint64_t __attribute__((ms_abi)) host_write_console_a(uint64_t h, uint64_t text,
							     uint64_t bytes, uint64_t wrote,
							     uint64_t reserved)
{
	(void)h; (void)text; (void)bytes; (void)reserved;
	if (wrote)
		*(uint32_t *)(uintptr_t)wrote = 0;
	return 0;
}
static uint64_t __attribute__((ms_abi)) host_free_console(void) { return 0; }
#else
static uint32_t con_owner_id(void)
{
	struct cup *c = cup_current();
	return c ? c->id : 0;
}

/* AllocConsole: 1 when this program now owns the screen, 0 when another program has it. The band
 * is drawn from the console's own description; a program that wants a band of its own passes one
 * with the gui.console call instead of this one. */
static uint64_t __attribute__((ms_abi)) host_alloc_console(void)
{
	if (!spark_gui || !spark_gui->console)
		return 0;
	return spark_gui->console(con_owner_id(), 0, 0, NULL) > 0 ? 1 : 0;
}

/* GetStdHandle(kind): the console has one handle for reading and for writing, and it is 1. */
static uint64_t __attribute__((ms_abi)) host_get_std_handle(uint64_t kind)
{
	(void)kind;
	if (!spark_gui || !spark_gui->console)
		return 0;
	return con_owner_id() ? 1 : 0;
}

/* WriteConsoleW(handle, text, chars, &written, reserved): UTF-16 in, characters on the screen. */
static uint64_t __attribute__((ms_abi)) host_write_console_w(uint64_t h, uint64_t text,
							     uint64_t chars, uint64_t wrote,
							     uint64_t reserved)
{
	char out[256];
	uint64_t done = 0;
	(void)reserved;
	if (!spark_gui || !spark_gui->console_write || h != 1 || chars == 0 ||
	    chars > (1ULL << 20))
		return 0;
	if (!con_owner_id())
		return 0;                /* the screen is not this program's to write on */
	if (gate_ok && !gate_ok(text, chars * 2))
		return 0;
	while (done < chars) {
		size_t n = (chars - done) < sizeof(out) - 1 ? (size_t)(chars - done)
							   : sizeof(out) - 1;
		const uint16_t *w = (const uint16_t *)img_at_n(text + done * 2, (uint64_t)n * 2);
		if (!w)
			break;
		for (size_t i = 0; i < n; i++)
			out[i] = (w[i] >= 0x20 && w[i] < 0x7F) ? (char)w[i]
							       : (w[i] == '\r' || w[i] == '\n' ||
								  w[i] == '\b' || w[i] == '\t')
									 ? (char)w[i] : '?';
		out[n] = '\0';
		if (!spark_gui->console_write(1, out))
			break;
		done += n;
	}
	if (wrote) {
		uint32_t n = (uint32_t)done;
		if (!img_put_n(wrote, &n, sizeof(n)))
			return 0;
	}
	return done == chars ? 1 : 0;
}

/* WriteConsoleA(handle, text, bytes, &written, reserved): ANSI bytes in. This is the call an ANSI
 * console program makes - its strings are bytes, and it says so by importing this function. The
 * conversion belongs at the boundary: the gate turns the bytes into the characters the screen
 * takes, so a program never has to widen its own text and the same program stays portable. */
static uint64_t __attribute__((ms_abi)) host_write_console_a(uint64_t h, uint64_t text,
							     uint64_t bytes, uint64_t wrote,
							     uint64_t reserved)
{
	char out[256];
	uint64_t done = 0;
	(void)reserved;
	/* Before the desktop opens a console, a program's output goes to the boot log rather than
	 * nowhere: a test program that fails during bring-up has to be able to say why. */
	bool no_console = !spark_gui || !spark_gui->console_write;
	if ((!no_console && h != 1) || bytes == 0 || bytes > (1ULL << 20))
		return 0;
	if (!con_owner_id())
		return 0;
	if (gate_ok && !gate_ok(text, bytes))
		return 0;
	while (done < bytes) {
		size_t n = (bytes - done) < sizeof(out) - 1 ? (size_t)(bytes - done)
							    : sizeof(out) - 1;
		const uint8_t *b = img_at_n(text + done, (uint64_t)n);
		if (!b)
			break;
		for (size_t i = 0; i < n; i++)
			out[i] = (b[i] >= 0x20 && b[i] < 0x7F) ? (char)b[i]
							       : (b[i] == '\r' || b[i] == '\n' ||
								  b[i] == '\b' || b[i] == '\t')
									 ? (char)b[i] : '?';
		out[n] = '\0';
		if (no_console) {
			kprintf("%s", out);
		} else if (!spark_gui->console_write(1, out)) {
			break;
		}
		done += n;
	}
	if (wrote) {
		uint32_t n = (uint32_t)done;
		if (!img_put_n(wrote, &n, sizeof(n)))
			return 0;
	}
	return done == bytes ? 1 : 0;
}

/* ReadConsoleInputW(handle, records, count, &read): one KEY_EVENT per call, and TRUE with zero
 * records when nothing is waiting, which is what a console inside a desktop does. */
static uint64_t __attribute__((ms_abi)) host_read_console_input_w(uint64_t h, uint64_t recs,
								  uint64_t count, uint64_t read,
								  uint64_t reserved)
{
	uint64_t value = 0;
	uint32_t n = 0;
	(void)reserved;
	if (!spark_gui || !spark_gui->console_key || h != 1 || count == 0 || count > 1024)
		return 0;
	if (!con_owner_id())
		return 0;
	if (gate_ok && !gate_ok(recs, 20))
		return 0;
	int64_t kind = spark_gui->console_key(1, 0, &value);
	if (kind < 0)
		return 0;
	if (kind == 1 || kind == 2) {
		uint8_t rec[20];
		uint16_t vk = 0, ch = 0;
		for (size_t i = 0; i < sizeof(rec); i++)
			rec[i] = 0;
		if (kind == 1) {
			ch = (uint16_t)(value & 0xFF);
			if (ch >= 'a' && ch <= 'z')
				vk = (uint16_t)(ch - 'a' + 'A');
			else if (ch >= 0x20 && ch < 0x7F)
				vk = ch;
		} else {
			/* enum kbd_special to a Windows virtual key, for the keys that matter */
			switch ((uint32_t)value) {
			case 1: vk = 0x0D; ch = 0x0D; break;    /* KBD_ENTER */
			case 2: vk = 0x08; ch = 0x08; break;    /* KBD_BACKSPACE */
			case 3: vk = 0x09; ch = 0x09; break;    /* KBD_TAB */
			case 4: vk = 0x1B; ch = 0x1B; break;    /* KBD_ESC */
			case 5: vk = 0x20; ch = 0x20; break;    /* KBD_SPACE */
			case 6: vk = 0x26; break;               /* KBD_UP */
			case 7: vk = 0x28; break;               /* KBD_DOWN */
			case 8: vk = 0x25; break;               /* KBD_LEFT */
			case 9: vk = 0x27; break;               /* KBD_RIGHT */
			case 10: vk = 0x24; break;              /* KBD_HOME */
			case 11: vk = 0x23; break;              /* KBD_END */
			case 12: vk = 0x2E; break;              /* KBD_DELETE */
			default: break;
			}
		}
		rec[0] = 1;                     /* EventType = KEY_EVENT */
		rec[4] = 1;                     /* bKeyDown = TRUE */
		rec[8] = 1;                     /* wRepeatCount = 1 */
		rec[10] = (uint8_t)(vk & 0xFF);
		rec[11] = (uint8_t)(vk >> 8);
		rec[14] = (uint8_t)(ch & 0xFF);
		rec[15] = (uint8_t)(ch >> 8);
		if (!img_put_n(recs, rec, sizeof(rec)))
			return 0;
		n = 1;
	}
	if (read) {
		uint32_t v = n;
		if (!img_put_n(read, &v, sizeof(v)))
			return 0;
	}
	return 1;
}

/* FreeConsole: the whole screen goes back, band and all. */
static uint64_t __attribute__((ms_abi)) host_free_console(void)
{
	if (!spark_gui || !spark_gui->console_release)
		return 0;
	return spark_gui->console_release(1) ? 1 : 0;
}

#endif /* HOST_TEST */

static const struct win32_binding bindings[] = {
	{ "user32.dll", "MessageBoxW", MSABI_CAST(host_message_box), "a Hearth dialog", 0 },
	{ "user32.dll", "MessageBoxA", MSABI_CAST(host_message_box_a), "a Hearth dialog", 0 },
	{ "user32.dll", "CreateWindowExW", MSABI_CAST(host_create_window), "a Hearth window", 0 },
	{ "user32.dll", "RegisterClassExW", MSABI_CAST(host_register_class), "the program's WndProc", 0 },
	{ "user32.dll", "ShowWindow", MSABI_CAST(host_show_window), "raises the window", 0 },
	{ "user32.dll", "UpdateWindow", MSABI_CAST(host_update_window), "true", 0 },
	{ "user32.dll", "GetMessageW", MSABI_CAST(host_get_message), "the window's queue", 0 },
	{ "user32.dll", "TranslateMessage", MSABI_CAST(host_translate_message), "true, no accelerators", 0 },
	{ "user32.dll", "DispatchMessageW", MSABI_CAST(host_dispatch_message), "calls the WndProc", 0 },
	{ "user32.dll", "PostQuitMessage", MSABI_CAST(host_post_quit_message), "ends the loop", 0 },
	{ "user32.dll", "DefWindowProcW", MSABI_CAST(host_def_window_proc), "the default handling", 0 },
	{ "kernel32.dll", "ExitProcess", MSABI_CAST(host_exit_process), "ends the run", 0 },
	{ "kernel32.dll", "GetCommandLineW", MSABI_CAST(host_get_command_line), "the program's name", 0 },
	{ "kernel32.dll", "GetTickCount", MSABI_CAST(host_get_tick_count), "a monotonic count", 0 },
	{ "kernel32.dll", "Sleep", MSABI_CAST(host_sleep), "gives the CPU up for that long", 0 },
	{ "kernel32.dll", "AllocConsole", MSABI_CAST(host_alloc_console),
	  "the whole screen, if no other program has it", 0 },
	{ "kernel32.dll", "GetStdHandle", MSABI_CAST(host_get_std_handle), "the console's handle, 1", 0 },
	{ "kernel32.dll", "WriteConsoleW", MSABI_CAST(host_write_console_w),
	  "UTF-16 characters on the screen", 0 },
	{ "kernel32.dll", "WriteConsoleA", MSABI_CAST(host_write_console_a),
	  "ANSI bytes on the screen", 0 },
	{ "kernel32.dll", "ReadConsoleInputW", MSABI_CAST(host_read_console_input_w),
	  "one KEY_EVENT, or TRUE with none waiting", 0 },
	{ "kernel32.dll", "FreeConsole", MSABI_CAST(host_free_console), "the screen goes back", 0 },
	{ "kernel32.dll", "GetLastError", MSABI_CAST(host_get_last_error), "the last error word", 0 },
	{ "kernel32.dll", "SetLastError", MSABI_CAST(host_set_last_error), "sets it", 0 },
	{ "kernel32.dll", "GetProcessHeap", MSABI_CAST(host_get_process_heap), "the one heap", 0 },
	{ "kernel32.dll", "HeapAlloc", MSABI_CAST(host_heap_alloc), "the kernel heap", 0 },
	{ "kernel32.dll", "HeapFree", MSABI_CAST(host_heap_free), "back to the kernel heap", 0 },
	{ "kernel32.dll", "HeapSize", MSABI_CAST(host_heap_size), "the block's usable bytes", 0 },
	{ "kernel32.dll", "GlobalAlloc", MSABI_CAST(host_global_alloc), "the kernel heap", 0 },
	{ "kernel32.dll", "GlobalFree", MSABI_CAST(host_global_free), "back to the kernel heap", 0 },
	{ "kernel32.dll", "GlobalLock", MSABI_CAST(host_global_lock), "the block itself", 0 },
	{ "kernel32.dll", "GlobalUnlock", MSABI_CAST(host_global_unlock), "true", 0 },
	{ "kernel32.dll", "GlobalSize", MSABI_CAST(host_global_size), "the block's usable bytes", 0 },
	{ "kernel32.dll", "LocalAlloc", MSABI_CAST(host_local_alloc), "the kernel heap", 0 },
	{ "kernel32.dll", "LocalFree", MSABI_CAST(host_local_free), "back to the kernel heap", 0 },
	{ "kernel32.dll", "lstrlenW", MSABI_CAST(host_lstrlen_w), "the UTF-16 length, NULL is 0", 0 },
	{ "kernel32.dll", "lstrlenA", MSABI_CAST(host_lstrlen_a), "the byte length, NULL is 0", 0 },
	{ "kernel32.dll", "MultiByteToWideChar", MSABI_CAST(host_multi_byte_to_wide),
	  "1252 or UTF-8 to UTF-16, NUL included", 0 },
	{ "kernel32.dll", "WideCharToMultiByte", MSABI_CAST(host_wide_char_to_multi_byte),
	  "UTF-16 back to 1252 or UTF-8", 0 },
	{ "kernel32.dll", "CompareStringA", MSABI_CAST(host_compare_string_a),
	  "1 less, 2 equal, 3 greater", 0 },
	{ "kernel32.dll", "CompareStringW", MSABI_CAST(host_compare_string_w),
	  "the same over UTF-16", 0 },
	{ "kernel32.dll", "GetCurrentDirectoryA", MSABI_CAST(host_get_current_directory),
	  "the tree's current directory", 0 },
	{ "kernel32.dll", "SetCurrentDirectoryA", MSABI_CAST(host_set_current_directory),
	  "a directory the tree has", 0 },
	{ "kernel32.dll", "GetFullPathNameA", MSABI_CAST(host_get_full_path_name),
	  "a path resolved against it", 0 },
	{ "kernel32.dll", "GetFileAttributesA", MSABI_CAST(host_get_file_attributes),
	  "0x10 directory, 0x20 file", 0 },
	{ "kernel32.dll", "GetEnvironmentVariableA", MSABI_CAST(host_get_environment_variable),
	  "the fixed environment", 0 },
	{ "kernel32.dll", "ExpandEnvironmentStringsA", MSABI_CAST(host_expand_environment_strings),
	  "%NAME% substituted", 0 },
	{ "kernel32.dll", "GetTempPathA", MSABI_CAST(host_get_temp_path), "/Temp/", 0 },
	{ "kernel32.dll", "GetWindowsDirectoryA", MSABI_CAST(host_get_windows_directory),
	  "/Windows", 0 },
	{ "kernel32.dll", "GetCommandLineA", MSABI_CAST(host_get_command_line_a),
	  "the run's command line, empty until there is one", 0 },
	{ "kernel32.dll", "GetVersion", MSABI_CAST(host_get_version),
	  "the same version, packed", 0 },
	{ "kernel32.dll", "GetVersionExA", MSABI_CAST(host_get_version_ex),
	  "the version ntver.c reports", 0 },
	{ "kernel32.dll", "GetACP", MSABI_CAST(host_get_acp), "1252", 0 },
	{ "kernel32.dll", "GetOEMCP", MSABI_CAST(host_get_oem_cp), "437", 0 },
	{ "kernel32.dll", "GetCurrentProcess", MSABI_CAST(host_get_current_process), "the pseudo-handle -1", 0 },
	{ "kernel32.dll", "GetCurrentThread", MSABI_CAST(host_get_current_thread), "the pseudo-handle -2", 0 },
	{ "kernel32.dll", "IsDebuggerPresent", MSABI_CAST(host_is_debugger_present), "no debugger, so 0", 0 },
	{ "kernel32.dll", "MulDiv", MSABI_CAST(host_mul_div), "rounds half away from zero; -1 on overflow", 0 },
	{ "kernel32.dll", "GetUserDefaultUILanguage", MSABI_CAST(host_get_user_ui_language), "0x0409", 0 },
	{ "kernel32.dll", "GetUserDefaultLangID", MSABI_CAST(host_get_user_default_lang_id), "0x0409", 0 },
	{ "kernel32.dll", "GetSystemDefaultLangID", MSABI_CAST(host_get_system_default_lang_id), "0x0409", 0 },
	{ "kernel32.dll", "GetThreadLocale", MSABI_CAST(host_get_thread_locale), "0x0409", 0 },
	{ "kernel32.dll", "GetSystemDefaultLCID", MSABI_CAST(host_get_system_default_lcid), "0x0409", 0 },
	{ "kernel32.dll", "GetUserDefaultLCID", MSABI_CAST(host_get_user_default_lcid), "0x0409", 0 },
	{ "kernel32.dll", "GetCurrentThreadId", MSABI_CAST(host_get_current_thread_id), "1", 0 },
	{ "kernel32.dll", "GetCurrentProcessId", MSABI_CAST(host_get_current_process_id), "1", 0 },
	{ "kernel32.dll", "CreateFileW", MSABI_CAST(host_create_file_w), "a slot on a VFS file", 0 },
	{ "kernel32.dll", "ReadFile", MSABI_CAST(host_read_file), "from the handle's position", 0 },
	{ "kernel32.dll", "WriteFile", MSABI_CAST(host_write_file), "at the handle's position", 0 },
	{ "kernel32.dll", "SetFilePointer", MSABI_CAST(host_set_file_pointer), "moves it", 0 },
	{ "kernel32.dll", "CloseHandle", MSABI_CAST(host_close_handle), "gives the slot back", 0 },
	{ "kernel32.dll", "InitializeCriticalSection", MSABI_CAST(host_init_critical_section), "clears it", 0 },
	{ "kernel32.dll", "DeleteCriticalSection", MSABI_CAST(host_delete_critical_section), "clears it", 0 },
	{ "kernel32.dll", "EnterCriticalSection", MSABI_CAST(host_enter_critical_section), "counts, one thread", 0 },
	{ "kernel32.dll", "LeaveCriticalSection", MSABI_CAST(host_leave_critical_section), "uncounts", 0 },
	{ "kernel32.dll", "InterlockedIncrement", MSABI_CAST(host_interlocked_increment), "a real atomic", 0 },
	{ "kernel32.dll", "InterlockedDecrement", MSABI_CAST(host_interlocked_decrement), "a real atomic", 0 },
	{ "kernel32.dll", "TlsAlloc", MSABI_CAST(host_tls_alloc), "the next free slot", 0 },
	{ "kernel32.dll", "TlsGetValue", MSABI_CAST(host_tls_get_value), "the slot's word", 0 },
	{ "kernel32.dll", "TlsSetValue", MSABI_CAST(host_tls_set_value), "sets it", 0 },
	{ "kernel32.dll", "WaitForSingleObject", MSABI_CAST(host_wait_for_single_object),
	  "refused: no scheduler, WAIT_FAILED and ERROR_NOT_SUPPORTED", 0 },
	{ "kernel32.dll", "GetModuleHandleW", MSABI_CAST(host_get_module_handle), "the program itself", 0 },
	{ "kernel32.dll", "OutputDebugStringW", MSABI_CAST(host_output_debug_string), "the log", 0 },
	{ "user32.dll", "BeginPaint", MSABI_CAST(host_begin_paint), "the surface a window paints into", 0 },
	{ "user32.dll", "EndPaint", MSABI_CAST(host_end_paint), "the paint is done", 0 },
	{ "user32.dll", "GetClientRect", MSABI_CAST(host_get_client_rect), "the client area", 0 },
	{ "user32.dll", "FillRect", MSABI_CAST(host_fill_rect), "a solid rectangle", 0 },
	{ "user32.dll", "InvalidateRect", MSABI_CAST(host_invalidate_rect), "repaint on the next frame", 0 },
	{ "user32.dll", "SetTextColor", MSABI_CAST(host_set_text_colour), "the text colour", 0 },
	{ "user32.dll", "SetBkColor", MSABI_CAST(host_set_bk_colour), "the background colour", 0 },
	{ "user32.dll", "CreateMenu", MSABI_CAST(host_create_menu), "a menu bar", 0 },
	{ "user32.dll", "AppendMenuW", MSABI_CAST(host_append_menu), "an item on the bar", 0 },
	{ "user32.dll", "SetMenu", MSABI_CAST(host_set_menu), "the bar on a window", 0 },
	{ "gdi32.dll", "TextOutW", MSABI_CAST(host_text_out), "text at a point", 0 },
	{ "gdi32.dll", "Rectangle", MSABI_CAST(host_rectangle), "a one-pixel frame", 0 },
	{ "gdi32.dll", "CreateSolidBrush", MSABI_CAST(host_create_solid_brush), "a brush is its colour", 0 },
	{ "gdi32.dll", "DeleteObject", MSABI_CAST(host_delete_object), "nothing to free", 0 },
	{ "gdi32.dll", "ChoosePixelFormat", MSABI_CAST(host_choose_pixel_format),
	  "the one RGBA format with a depth buffer", 0 },
	{ "gdi32.dll", "SetPixelFormat", MSABI_CAST(host_set_pixel_format), "accept it on the window", 0 },
	{ "gdi32.dll", "DescribePixelFormat", MSABI_CAST(host_describe_pixel_format),
	  "fill the descriptor", 0 },
	/* opengl32.dll: the native OpenGL 1.1 subset in kernel/gpu/glapi.c, driving the software
	 * rasteriser in kernel/gpu/gl.c. No Cinder machine, no translator, no interpreter. */
	{ "opengl32.dll", "glClear", MSABI_CAST(api_gl_clear), "the drawable, colour and depth", 1 },
	{ "opengl32.dll", "glClearColor", MSABI_CAST(api_gl_clear_color), "the colour glClear fills with", 1 },
	{ "opengl32.dll", "glClearDepth", MSABI_CAST(api_gl_clear_depth), "the depth glClear leaves", 1 },
	{ "opengl32.dll", "glViewport", MSABI_CAST(api_gl_viewport), "the pixel rectangle to draw in", 1 },
	{ "opengl32.dll", "glMatrixMode", MSABI_CAST(api_gl_matrix_mode), "modelview or projection", 1 },
	{ "opengl32.dll", "glLoadIdentity", MSABI_CAST(api_gl_load_identity), "the current matrix", 1 },
	{ "opengl32.dll", "glPushMatrix", MSABI_CAST(api_gl_push_matrix), "save the current matrix", 1 },
	{ "opengl32.dll", "glPopMatrix", MSABI_CAST(api_gl_pop_matrix), "restore it", 1 },
	{ "opengl32.dll", "glFrustum", MSABI_CAST(api_gl_frustum), "a perspective projection", 1 },
	{ "opengl32.dll", "glOrtho", MSABI_CAST(api_gl_ortho), "an orthographic projection", 1 },
	{ "opengl32.dll", "glTranslatef", MSABI_CAST(api_gl_translatef), "move the current matrix", 1 },
	{ "opengl32.dll", "glRotatef", MSABI_CAST(api_gl_rotatef), "turn it about an axis", 1 },
	{ "opengl32.dll", "glScalef", MSABI_CAST(api_gl_scalef), "scale it", 1 },
	{ "opengl32.dll", "glBegin", MSABI_CAST(api_gl_begin), "start a primitive", 1 },
	{ "opengl32.dll", "glEnd", MSABI_CAST(api_gl_end), "draw it", 1 },
	{ "opengl32.dll", "glVertex2f", MSABI_CAST(api_gl_vertex2f), "a vertex, z = 0", 1 },
	{ "opengl32.dll", "glVertex3f", MSABI_CAST(api_gl_vertex3f), "a vertex", 1 },
	{ "opengl32.dll", "glColor3f", MSABI_CAST(api_gl_color3f), "the colour of the vertices after it", 1 },
	{ "opengl32.dll", "glColor4f", MSABI_CAST(api_gl_color4f), "the same, alpha ignored", 1 },
	{ "opengl32.dll", "glNormal3f", MSABI_CAST(api_gl_normal3f), "a normal for the one light", 1 },
	{ "opengl32.dll", "glLightfv", MSABI_CAST(api_gl_light_fv), "GL_LIGHT0 position, ambient, diffuse", 1 },
	{ "opengl32.dll", "glMaterialfv", MSABI_CAST(api_gl_material_fv), "front ambient and diffuse", 1 },
	{ "opengl32.dll", "glBindTexture", MSABI_CAST(api_gl_bind_texture), "which image the draws sample", 1 },
	{ "opengl32.dll", "glTexImage2D", MSABI_CAST(api_gl_tex_image_2d), "upload RGBA pixels", 1 },
	{ "opengl32.dll", "glTexCoord2f", MSABI_CAST(api_gl_tex_coord_2f), "a texture coordinate", 1 },
	{ "opengl32.dll", "glTexParameteri", MSABI_CAST(api_gl_tex_parameter_i), "nearest, clamped", 1 },
	{ "opengl32.dll", "glTexEnvi", MSABI_CAST(api_gl_tex_env_i), "GL_MODULATE only", 1 },
	{ "opengl32.dll", "glBlendFunc", MSABI_CAST(api_gl_blend_func), "src alpha, add, or opaque", 1 },
	{ "opengl32.dll", "glEnable", MSABI_CAST(api_gl_enable), "GL_DEPTH_TEST, or ignored", 1 },
	{ "opengl32.dll", "glDisable", MSABI_CAST(api_gl_disable), "the same, off", 1 },
	{ "opengl32.dll", "glDepthFunc", MSABI_CAST(api_gl_depth_func), "GL_LESS or GL_LEQUAL", 1 },
	{ "opengl32.dll", "glShadeModel", MSABI_CAST(api_gl_shade_model), "flat or smooth", 1 },
	{ "opengl32.dll", "glFlush", MSABI_CAST(api_gl_flush), "nothing to flush: already drawn", 1 },
	{ "opengl32.dll", "glFinish", MSABI_CAST(api_gl_finish), "the same", 1 },
	{ "opengl32.dll", "glGetError", MSABI_CAST(api_gl_get_error), "the last GL error", 1 },
	{ "opengl32.dll", "glGetString", MSABI_CAST(api_gl_get_string), "version, renderer, vendor", 1 },
	{ "opengl32.dll", "wglCreateContext", MSABI_CAST(api_wgl_create_context), "a GL context", 1 },
	{ "opengl32.dll", "wglMakeCurrent", MSABI_CAST(api_wgl_make_current), "bind it to a window", 1 },
	{ "opengl32.dll", "wglGetCurrentContext", MSABI_CAST(api_wgl_get_current_context), "the context, or 0", 1 },
	{ "opengl32.dll", "wglDeleteContext", MSABI_CAST(api_wgl_delete_context), "drop it and its depth buffer", 1 },
	{ "opengl32.dll", "wglSwapBuffers", MSABI_CAST(api_wgl_swap_buffers), "show the frame", 1 },
	{ "opengl32.dll", "wglGetProcAddress", MSABI_CAST(api_wgl_get_proc_address), "0: 1.1 core only", 1 },
};

#define BINDING_COUNT (sizeof(bindings) / sizeof(bindings[0]))

/*
 * Two capacities this table has to fit inside, checked when the kernel is built rather than
 * noticed when a program will not load. The first is the host test bed's stub page: one 32-byte
 * stub per binding, handed out by index. The second is the gate's selector window: a stub's
 * selector is W32_SEL_BASE + index, and syscall_dispatch claims 0x10000..0x10FFF for it.
 */
_Static_assert(BINDING_COUNT <= GLAPI_THUNK_SLOTS,
	       "the Win32 binding table has more entries than the test bed's OpenGL stub page holds");
_Static_assert(BINDING_COUNT + 2 <= 0xFFFu,
	       "the Win32 binding table outgrew the gate's selector window (0x10000..0x10FFF)");

/* ---- DLLs written in Cinder: each translated export gets one ms_abi stub that passes its four
 * argument registers to the translator. The slot number is fixed per stub, so no state is shared. */
#define LT_STUB(n) static uint64_t __attribute__((ms_abi)) lt_stub##n(uint64_t a, uint64_t b, \
	uint64_t c, uint64_t d) { uint64_t v[4] = { a, b, c, d }; return lt_call(n, v, 4); }
LT_STUB(0) LT_STUB(1) LT_STUB(2) LT_STUB(3) LT_STUB(4) LT_STUB(5)
LT_STUB(6) LT_STUB(7) LT_STUB(8) LT_STUB(9) LT_STUB(10) LT_STUB(11)
static uint64_t (*const lt_stubs[LT_EXPORTS])(void) = {
	MSABI_CAST(lt_stub0), MSABI_CAST(lt_stub1), MSABI_CAST(lt_stub2), MSABI_CAST(lt_stub3),
	MSABI_CAST(lt_stub4), MSABI_CAST(lt_stub5), MSABI_CAST(lt_stub6), MSABI_CAST(lt_stub7),
	MSABI_CAST(lt_stub8), MSABI_CAST(lt_stub9), MSABI_CAST(lt_stub10), MSABI_CAST(lt_stub11),
};

uint64_t host_import_thunk(const char *dll, const char *name)
{
	for (unsigned i = 0; i < BINDING_COUNT; i++)
		if (!strcmp(bindings[i].dll, dll) && !strcmp(bindings[i].name, name)) {
#ifdef HOST_TEST
			if (bindings[i].abi == 1) {
				/* a Windows OpenGL function: the program put its floats in xmm0-xmm3, so
				 * the call goes through the stub that spills them first */
				void *t = glapi_host_thunk((void *)(uintptr_t)bindings[i].fn, (int)i);
				return t ? (uint64_t)(uintptr_t)t : 0;
			}
#endif
			return (uint64_t)(uintptr_t)bindings[i].fn;
		}
	int slot = lt_find(dll, name);
	if (slot >= 0)
		return (uint64_t)(uintptr_t)lt_stubs[slot];
	return 0;
}

/* What an import of this name becomes, for `peimports`; NULL when it is not bound. */
const char *win32_import_note(const char *dll, const char *name)
{
	for (unsigned i = 0; i < BINDING_COUNT; i++)
		if (!strcmp(bindings[i].dll, dll) && !strcmp(bindings[i].name, name))
			return bindings[i].note;
	return NULL;
}

unsigned win32_binding_count(void)
{
	return (unsigned)BINDING_COUNT;
}

const char *win32_binding_dll(unsigned i)
{
	return i < BINDING_COUNT ? bindings[i].dll : NULL;
}

const char *win32_binding_name(unsigned i)
{
	return i < BINDING_COUNT ? bindings[i].name : NULL;
}

const char *win32_binding_note(unsigned i)
{
	return i < BINDING_COUNT ? bindings[i].note : NULL;
}

/* A click inside a window a program opened. The window manager hands it over as (owner, message,
 * lParam) with the point in content coordinates; the personality turns it into what the program
 * expects: a menu hit becomes WM_COMMAND, anything else WM_LBUTTONDOWN below the menu bar. */
static bool click_to_message(struct win32_window *sw, int x, int y)
{
	if (!sw || !sw->wndproc)
		return false;
	struct msg m;
	m.hwnd = sw->hwnd;
	m.lparam = 0;
	if (sw->menu >= 0 && wmenus[sw->menu].used) {
		struct win32_menu *mm = &wmenus[sw->menu];
		if (y < WIN32_MENU_H) {
			int tx = 8;
			for (int i = 0; i < mm->count; i++) {
				int tw = (int)strlen(mm->label[i]) * 8;
				if (x >= tx && x < tx + tw) {
					m.id = 0x0111;          /* WM_COMMAND */
					m.wparam = mm->id[i];
					if (msgq_push(&sw->q, &m) && current)
						current->messages++;
					return true;
				}
				tx += tw + 16;
			}
			return false;
		}
		y -= WIN32_MENU_H;
	}
	m.id = 0x0201;                                  /* WM_LBUTTONDOWN */
	m.wparam = 1;                                   /* MK_LBUTTON */
	m.lparam = ((uint64_t)(uint32_t)(y & 0xFFFF) << 16) | (uint32_t)(x & 0xFFFF);
	if (!msgq_push(&sw->q, &m))
		return false;
	if (current)
		current->messages++;
	return true;
}

void win32_pump(void);
/* The Win32 window that the window manager's window stands for. Every PE window has the same owner
 * id, so the window id is the only thing that can tell two of them apart. */
static struct win32_window *win_by_window(int id)
{
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (wwindows[i].used && wwindows[i].win == id && wwindows[i].wndproc)
			return &wwindows[i];
	return NULL;
}

static void host_window_message(uint32_t owner, int win, uint32_t msg, uint64_t wparam,
				uint64_t lparam)
{
	(void)wparam;
	if (owner != WIN32_CUP_OWNER || msg != WM_MSG_LBUTTONDOWN)
		return;
	/* The window that was clicked, not the first one in the table: with two programs' windows up,
	 * the first one belongs to somebody else, and the click went there. */
	struct win32_window *sw = win_by_window(win);
	if (!sw)
		return;
	int x = (int)(lparam & 0xFFFF);
	int y = (int)((lparam >> 16) & 0xFFFF);
	click_to_message(sw, x, y);
	win32_pump();
}

#ifdef HOST_TEST
/* What the layer believes a window is: the client rect the program is told, and the pixels kept for
 * it. The suite needs both to see a window grow. */
int win32_test_window_id(void)
{
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (wwindows[i].used && wwindows[i].wndproc)
			return wwindows[i].win;
	return 0;
}

void win32_test_window_size(int *cw, int *ch, int *bw, int *bh)
{
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (wwindows[i].used && wwindows[i].wndproc) {
			if (cw)
				*cw = wwindows[i].cw;
			if (ch)
				*ch = wwindows[i].ch;
			if (bw)
				*bw = wwindows[i].bw;
			if (bh)
				*bh = wwindows[i].bh;
			return;
		}
}

/* The growth rule on a window built here, so the cap can be reached without a screen: the same
 * grow_back the paint path calls, on the same struct. */
bool win32_test_grow(int from_w, int from_h, int to_w, int to_h, int *out_w, int *out_h)
{
	struct win32_window w;
	memset(&w, 0, sizeof w);
	w.bw = from_w;
	w.bh = from_h;
	w.back = gate_alloc((size_t)from_w * (size_t)from_h * 4);
	if (!w.back)
		return false;
	bool ok = grow_back(&w, to_w, to_h);
	if (out_w)
		*out_w = w.bw;
	if (out_h)
		*out_h = w.bh;
	gate_free(w.back);
	return ok;
}

/* Grow a window whose top-left pixel is marked: the mark must survive, and the new area is white. */
bool win32_test_grow_keeps(int from_w, int from_h, int to_w, int to_h)
{
	struct win32_window w;
	memset(&w, 0, sizeof w);
	w.bw = from_w;
	w.bh = from_h;
	w.back = gate_alloc((size_t)from_w * (size_t)from_h * 4);
	if (!w.back)
		return false;
	uint32_t mark = gui_rgb(0x12, 0x34, 0x56), white = gui_rgb(0xFF, 0xFF, 0xFF);
	for (int i = 0; i < from_w * from_h; i++)
		w.back[i] = white;
	w.back[0] = mark;
	w.back[(size_t)(from_h - 1) * (size_t)from_w + (size_t)(from_w - 1)] = mark;
	bool ok = grow_back(&w, to_w, to_h);
	if (ok)
		ok = w.back[0] == mark &&
		     w.back[(size_t)(from_h - 1) * (size_t)to_w + (size_t)(from_w - 1)] == mark &&
		     w.back[(size_t)(to_h - 1) * (size_t)to_w + (size_t)(to_w - 1)] == white &&
		     w.back[(size_t)(from_h - 1) * (size_t)to_w + (size_t)from_w] == white;
	gate_free(w.back);
	return ok;
}

/* GetClientRect's answer for the live window, through the same function the import calls. */
bool win32_test_client_rect(int32_t r[4])
{
	for (unsigned i = 0; i < WIN32_WINDOWS; i++)
		if (wwindows[i].used && wwindows[i].wndproc)
			return client_rect_of(wwindows[i].hwnd, r);
	return false;
}
#endif

bool win32_run(const uint8_t *image, size_t size, struct win32_result *out)
{
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));
	if (!image || size < 0x40) {
		snprintf(out->failed, sizeof(out->failed), "no image");
		return false;
	}
	note_host_stack();
	reset_run_state();
	wm_set_message_hook(host_window_message);
	struct pe_image img;
	enum pe_err e = pe_parse(&img, image, size);
	if (e != PE_OK) {
		snprintf(out->failed, sizeof(out->failed), "parse: %s", pe_err_str(e));
		return false;
	}
	size_t span = img.image_size ? img.image_size : size;
	if (span < size)
		span = size;
	/* executable memory: this is where the program's own code runs from */
	uint8_t *mem = exec_alloc(span);
	if (!mem) {
		snprintf(out->failed, sizeof(out->failed), "no memory (the program arena holds %u KiB)",
			 (unsigned)(exec_cap() / 1024));
		return false;
	}
	memset(mem, 0, span);
	/* headers, then every section at its RVA: the file's layout is not the image's */
	size_t hdr = img.headers_size < size ? img.headers_size : size;
	if (hdr > span)
		hdr = span;
	memcpy(mem, image, hdr);
	for (unsigned i = 0; i < img.section_count; i++) {
		const struct pe_section *s = &img.sec[i];
		if (s->raw_off >= size || s->rva >= span)
			continue;
		size_t n = s->raw_size;
		if (s->raw_off + n > size)
			n = size - s->raw_off;
		if (s->rva + n > span)
			n = span - s->rva;
		memcpy(mem + s->rva, image + s->raw_off, n);
	}
	out->base = (uint64_t)(uintptr_t)mem;
	out->entry = out->base + img.entry_rva;
	out->relocations = 0;

	/* bind the imports */
	struct win32_import list[WIN32_MAX_IMPORTS];
	unsigned n = walk_imports(image, size, &img, list, WIN32_MAX_IMPORTS);
	out->imports = n;
	if (n >= WIN32_MAX_IMPORTS) {
		snprintf(out->failed, sizeof(out->failed), "more than %d imports", WIN32_MAX_IMPORTS);
		return false;
	}
	dbg_bind_count = 0;
	for (unsigned i = 0; i < n; i++) {
		uint64_t thunk = host_import_thunk(list[i].dll, list[i].name);
		if (dbg_bind_count < WIN32_MAX_IMPORTS) {
			unsigned b = dbg_bind_count++;
			unsigned k = 0;
			while (list[i].dll[k] && k + 1 < sizeof(dbg_bindings[b].dll)) {
				dbg_bindings[b].dll[k] = list[i].dll[k];
				k++;
			}
			dbg_bindings[b].dll[k] = '\0';
			k = 0;
			while (list[i].name[k] && k + 1 < sizeof(dbg_bindings[b].name)) {
				dbg_bindings[b].name[k] = list[i].name[k];
				k++;
			}
			dbg_bindings[b].name[k] = '\0';
			dbg_bindings[b].iat_rva = list[i].iat_rva;
			dbg_bindings[b].thunk = thunk;
		}
		unsigned sw = img.pe32 ? 4u : 8u;
		if (!thunk || list[i].iat_rva + sw > span ||
		    (sw == 4 && (thunk >> 32) != 0)) {
			out->denied++;
			/* A name that is in the table but has no thunk is not a missing API: in the test
			 * bed it means the stub page had no slot left, so the message says which it is
			 * instead of sending the next person after a function that is right there. */
			bool bound = win32_import_note(list[i].dll, list[i].name) != NULL;
			snprintf(out->failed, sizeof(out->failed), "%.12s!%.20s%s", list[i].dll,
				 list[i].name[0] ? list[i].name : "#ordinal",
				 bound ? " (bound, no stub slot left)" : "");
			exec_free(mem, span);
			return false;
		}
		for (unsigned k = 0; k < sw; k++)
			mem[list[i].iat_rva + k] = (uint8_t)((thunk >> (8 * k)) & 0xFF);
	}

	loaded_image = mem;
	loaded_base = out->base;
	loaded_size = span;
	current = out;
	out->loaded = true;
	typedef uint64_t (*entry_fn)(void) __attribute__((ms_abi));
	entry_fn entry = (entry_fn)(uintptr_t)(mem + img.entry_rva);
	in_run = true;
#ifdef HOST_TEST
	if (setjmp(back_to_runner) == 0)
		(void)entry();
	else
		out->ran = true;
#else
	if (setjmp(back_to_runner) == 0)
		kenter((uint64_t)(uintptr_t)entry, pe_stack + sizeof(pe_stack));
	else
		out->ran = true;
#endif
	in_run = false;
	last_run = *out;
	current = NULL;
	/* The image stays mapped. A program's windows keep painting from its code after its entry
	 * point has returned, which is what a real process does; the next run unmaps it. */
	kept_image = mem;
	kept_span = span;
	return true;
}

/* End the last program: close its windows and forget its classes and menus. */
void win32_stop(void)
{
	reset_run_state();
}

/* After a program's entry point has returned, its window is still live: this delivers whatever is
 * queued for it (a click turned into WM_COMMAND, a typed character) by calling its window
 * procedure, which is what its own message loop would have done. A posted quit closes it. */
void win32_pump(void)
{
	if (!kept_image || in_run)
		return;
	struct win32_window *sw = win_first();
	if (!sw || !sw->wndproc)
		return;
	typedef uint64_t (*wndproc_fn)(uint64_t, uint64_t, uint64_t, uint64_t) __attribute__((ms_abi));
	struct win32_result *saved = current;
	current = &last_run;
	struct msg m;
	unsigned guard = 0;
	while (guard++ < 64 && msgq_pop(&sw->q, &m)) {
		wndproc_fn proc = (wndproc_fn)(uintptr_t)sw->wndproc;
		last_run.dispatched++;
		(void)proc(m.hwnd, m.id, m.wparam, m.lparam);
		sw = win_first();
		if (!sw || !sw->wndproc)
			break;
	}
	current = saved;
	if (quit_posted)
		reset_run_state();
}

/* A character typed while a program's window has the focus. */
bool win32_type(unsigned ch)
{
	/* The character goes to the focused window, not to the first one in the table: a program
	 * started from the shell is not the first window, and typing into a window the person is not
	 * looking at is worse than typing into nothing. With no Win32 window focused there is nothing
	 * to type into, so this answers false rather than guessing at one. */
	struct win32_window *sw = win_focused();
	if (!sw || !sw->used || !sw->wndproc)
		return false;
	struct msg c;
	c.hwnd = sw->hwnd;
	c.id = 0x0102;                     /* WM_CHAR */
	c.wparam = ch;
	c.lparam = 1;
	if (!msgq_push(&sw->q, &c))
		return false;
	/* A program the kernel is running itself has no loop of its own, so the message is dispatched
	 * here. A program started from the shell does have one: it is a Cup with its own address space
	 * and its own GetMessageW loop, which picks this up exactly as it picks up a click - the same
	 * road, already proven by every click that works. Pumping for it would be the kernel calling
	 * into a program that is already running. kept_image is the test for the first case, not a
	 * test of whether a window can be typed into at all: it is NULL for every program a person
	 * started from the shell, which is why typing never reached one. */
	if (kept_image)
		win32_pump();
	return true;
}

/* ================================================================================================
 * The ring-3 gate. A program in a Cup reaches the personality through one stub per import: the
 * stub moves the Win64 argument registers into the syscall registers, passes a pointer to its own
 * stack (for arguments beyond the fourth, as CreateWindowExW needs) and enters the kernel with
 * the selector W32_SEL_BASE + index. Every pointer the program hands in is checked against its
 * Cup's ranges before the kernel reads it; a fault in the program kills the Cup, not the kernel.
 * DispatchMessageW is the one import with a stub of its own: calling the window procedure has to
 * happen in ring 3, so the stub asks the kernel for the procedure's address and calls it itself.
 * ============================================================================================== */

#define W32_SEL_BASE 0x10000u

extern const uint8_t w32_stub_start[], w32_stub_imm[], w32_stub_end[];
extern const uint8_t w32_disp_start[], w32_disp_imm[], w32_disp_end[];

__asm__(".text\n.globl w32_stub_start\nw32_stub_start:\n"
	/* The four xmm registers a Windows OpenGL call puts its floats in. The kernel is built
	 * without floating point, so they are spilled to the program's own stack here and read
	 * back as four more arguments. Windows has no red zone, so this never touches a program's
	 * locals. */
	"sub $32,%rsp\n"
	"movq %xmm0,0(%rsp)\nmovq %xmm1,8(%rsp)\nmovq %xmm2,16(%rsp)\nmovq %xmm3,24(%rsp)\n"
	"push %rdi\npush %rsi\nmov %rcx,%rdi\nmov %rdx,%rsi\nmov %r8,%rdx\nmov %r9,%r10\n"
	"lea 48(%rsp),%r8\n.byte 0xB8\n.globl w32_stub_imm\nw32_stub_imm:\n.long 0x7fffffff\n"
	"syscall\npop %rsi\npop %rdi\nadd $32,%rsp\nret\n.globl w32_stub_end\nw32_stub_end:\n"
	".globl w32_disp_start\nw32_disp_start:\n"
	"push %rbx\npush %rdi\nsub $40,%rsp\nmov %rcx,%rbx\nmov (%rbx),%rdi\n"
	".byte 0xB8\n.globl w32_disp_imm\nw32_disp_imm:\n.long 0x7fffffff\n"
	"syscall\ntest %rax,%rax\njz 1f\nmov (%rbx),%rcx\nmov 8(%rbx),%edx\nmov 16(%rbx),%r8\n"
	"mov 24(%rbx),%r9\ncall *%rax\n1:\nadd $40,%rsp\npop %rdi\npop %rbx\nret\n"
	".globl w32_disp_end\nw32_disp_end:\n");

/* index 1.. into the binding table; the dispatch lookup is the entry after the last binding */
static unsigned gate_index(const char *dll, const char *name)
{
	for (unsigned i = 0; i < BINDING_COUNT; i++)
		if (!strcmp(bindings[i].dll, dll) && !strcmp(bindings[i].name, name))
			return i + 1;
	/* The C runtime keeps its own table, in its own range: the gate's table is numbered from 1
	 * and BINDING_COUNT + 1 is the DispatchMessageW lookup, so a runtime that shared the
	 * numbering would be a number that means two things. */
	if (!strcmp(dll, "msvcrt.dll")) {
		unsigned m = msvcrt_find(name);
		if (m)
			return MSVCRT_SEL_BASE + (m - 1);
	}
	return 0;
}

/* The pe_load stub hook: bytes for one import, or 0 when the table has no such name. */

/* ---- the capability policy ------------------------------------------------------------------ */
/* Outside the host-build guard on purpose. The policy is the one part of the gate whose value is
 * that it can be tested cheaply, so a host build keeps it whole: the same array, the same
 * predicate, the same selfcheck. Only the entry page and the paging around it are kernel-only. */
/* The capability each import answers to, filled from grants.c once, here, when the gate is set
 * up: the file surface answers to SPARK_CAP_FILE rather than to "the gate started this Cup". */
static uint8_t binding_cap_of[BINDING_COUNT];
/* Imports refused for want of a capability, so a boot can show the rule being applied. */
static unsigned gate_cap_refusals;

/* One rule, used by the call path and by the selfcheck, so the check cannot pass while the call
 * path does something else. */
static bool binding_allowed(unsigned sel, const struct cup *c)
{
	if (!sel || sel > BINDING_COUNT)
		return false;
	uint8_t cap = binding_cap_of[sel - 1];
	return cap == SPARK_CAP_NONE || cup_has_cap(c, cap);
}

#ifndef HOST_TEST
/* ---- the gate's entry page ---------------------------------------------------------------- */

/*
 * A program's import is a slot in one page of its own address space: fixed stride, read-only,
 * executable, written when the image is loaded and never afterwards. The entry carries its own
 * number in its own code, but the number the gate acts on comes from the RIP the syscall was made
 * at, checked against the bytes in that slot. So a register the program owns cannot choose a
 * binding: only an entry the kernel wrote can, and only for an import this image actually has.
 */
#define GATE_STRIDE CUP_GATE_STRIDE

/* The check, run before every program starts: the imports that reach a file answer to
 * SPARK_CAP_FILE, a Cup without the bit is refused them, and a Cup with it is not. It calls the
 * same predicate the call path calls, so it cannot pass while the call path does something else. */
bool w32_gate_cap_selfcheck(char *why, size_t whycap)
{
	static struct cup none, file;
	memset(&none, 0, sizeof none);
	memset(&file, 0, sizeof file);
	file.caps = cup_cap_bit(SPARK_CAP_FILE);
	unsigned sel = 0, files = 0;
	for (unsigned i = 0; i < BINDING_COUNT; i++) {
		if (binding_cap_of[i] == SPARK_CAP_FILE)
			files++;
		if (!strcmp(bindings[i].dll, "kernel32.dll") &&
		    !strcmp(bindings[i].name, "CreateFileW"))
			sel = i + 1;
	}
	if (!sel) {
		ksnprintf(why, whycap, "CreateFileW is not a binding, so the file rule guards nothing");
		return false;
	}
	if (files < 5) {
		ksnprintf(why, whycap, "%u of the five file imports answer to SPARK_CAP_FILE, not %u",
			  files, 5);
		return false;
	}
	if (binding_allowed(sel, &none)) {
		ksnprintf(why, whycap, "CreateFileW was allowed to a Cup with no SPARK_CAP_FILE");
		return false;
	}
	if (!binding_allowed(sel, &file)) {
		ksnprintf(why, whycap, "CreateFileW was refused a Cup that holds SPARK_CAP_FILE");
		return false;
	}
	ksnprintf(why, whycap,
		  "%u file imports answer to SPARK_CAP_FILE; CreateFileW refused without it, allowed "
		  "with it", files);
	return true;
}

void win32_gate_cup(struct cup *c)
{
	gate_cup = c;
	for (unsigned i = 0; i < BINDING_COUNT; i++)
		binding_cap_of[i] = win32_binding_cap(bindings[i].dll, bindings[i].name);
	gate_slot_count = 0;
	gate_refused_page = 0;
	gate_refused_bytes = 0;
	gate32_accepted = 0;
	gate32_refused_page = 0;
	gate32_refused_bytes = 0;
	gate32_refused_sel = 0;
	memset(gate_slot_sel, 0, sizeof gate_slot_sel);
	memset(gate_slot_disp, 0, sizeof gate_slot_disp);
}

/* The bytes of one entry: the stub the gate has always used, with its own number in its own
 * immediate. Returns the length, or 0 when the template does not fit a slot. */
static size_t gate_entry_bytes(uint32_t sel, bool disp, uint8_t *code, size_t cap)
{
	const uint8_t *a = disp ? w32_disp_start : w32_stub_start;
	size_t n = (size_t)((disp ? w32_disp_end : w32_stub_end) - a);
	size_t imm = (size_t)((disp ? w32_disp_imm : w32_stub_imm) - a);
	if (n == 0 || n > cap)
		return 0;
	memcpy(code, a, n);
	code[imm] = (uint8_t)sel;
	code[imm + 1] = (uint8_t)(sel >> 8);
	code[imm + 2] = (uint8_t)(sel >> 16);
	code[imm + 3] = (uint8_t)(sel >> 24);
	return n;
}

/* Where the syscall instruction sits inside an entry of this form. The same for every entry of
 * the same kind, because every entry of a kind is the same bytes. */
static size_t gate_entry_syscall(const uint8_t *code, size_t n)
{
	for (size_t i = 0; i + 1 < n; i++)
		if (code[i] == 0x0F && code[i + 1] == 0x05)
			return i;
	return (size_t)-1;
}

uint64_t w32_gate_thunk(const char *module, size_t mod_len, const char *fn, size_t fn_len)
{
	char d[32], f[48];
	if (!gate_cup || !gate_cup->gate_va || gate_slot_count >= gate_cup->gate_slots)
		return 0;
	if (mod_len == 0 || mod_len >= sizeof(d) || fn_len == 0 || fn_len >= sizeof(f))
		return 0;
	for (size_t i = 0; i < mod_len; i++)
		d[i] = (module[i] >= 'A' && module[i] <= 'Z') ? (char)(module[i] + 32) : module[i];
	d[mod_len] = '\0';
	memcpy(f, fn, fn_len);
	f[fn_len] = '\0';
	unsigned idx = gate_index(d, f);
	if (!idx)
		return 0;
	bool disp = !strcmp(d, "user32.dll") && !strcmp(f, "DispatchMessageW");
	uint32_t dsel = disp ? (uint32_t)BINDING_COUNT + 1u : idx;   /* what w32_gate_call acts on */
	uint8_t code[GATE_STRIDE];
	memset(code, 0x90, sizeof code);   /* the rest of the slot is nop, so its bytes are known */
	if (!gate_entry_bytes(W32_SEL_BASE + dsel, disp, code, sizeof code))
		return 0;
	unsigned slot = gate_slot_count;
	uint64_t va = gate_cup->gate_va + (uint64_t)slot * GATE_STRIDE;
	uint8_t *p = vmm_window(&gate_cup->space, va, NULL);
	if (!p)
		return 0;
	memcpy(p, code, sizeof code);
	gate_slot_sel[slot] = dsel;
	gate_slot_disp[slot] = disp;
	gate_slot_count++;
	return va;
}

/* ---------------------------------------------------------------- the 32-bit entry */
/*
 * A 32-bit program cannot use the 64-bit entry: SYSCALL is invalid in compatibility mode, so it
 * takes #UD rather than reaching the kernel. It comes in through `int 0x80` instead, on a gate
 * ring 3 may take (IDT 0x80, DPL3), and the CPU pushes a 32-bit frame: EIP, CS, EFLAGS, ESP, SS.
 *
 * The checks are the same three as the 64-bit entry, and they are here rather than in a copy of
 * the 64-bit code so there is one place to read them:
 *   1. the return EIP must be the byte after an `int 0x80`, inside the gate page;
 *   2. the bytes around it must be the bytes the kernel wrote, compared in full;
 *   3. every refusal is counted, in its own counters, so a boot prints a number and not an absence.
 * The binding is chosen by the slot, which is the slot the kernel wrote, not by anything the
 * program put in a register.
 */
/*
 * The frame is the long-mode one, five eight-byte fields, with the program's EIP and ESP
 * zero-extended into it. That is measured, not assumed: the fault path already decodes a fault
 * taken in compatibility mode through the 64-bit trapframe and prints rip 0x400005 with cs 0x1b,
 * which it could not do if the CPU had pushed five four-byte fields. Reading this frame as five
 * 32-bit fields reads EIP correctly and CS as the top half of RIP, which is zero - so the check
 * refuses every call, for a reason that has nothing to do with the caller. The width of the frame
 * is not what says a program is 32-bit; CS says it.
 */
struct compat_frame {
	uint64_t eip, cs, eflags, esp, ss;
};

/* Which check refused the last 32-bit entry: a refusal has to name itself, or the count is a
 * number with no cause. 1 no Cup, 2 not the gate's Cup, 3 not user32, 4 no gate page,
 * 5 the frame is not 32-bit, 6 the EIP is not after an int 0x80 in the page, 7 no window,
 * 8 the bytes are not the kernel's. */
static unsigned gate32_why;
/* The frame the handler last saw, kept so a boot can print what it refused rather than only how
 * many. A count with no frame beside it sends the next person to the disassembler. */
static struct compat_frame gate32_last;
static bool gate32_last_seen;

unsigned w32_gate_compat_why(void)
{
	return gate32_why;
}

const char *w32_gate_compat_why_name(unsigned why)
{
	switch (why) {
	case 0: return "accepted";
	case 1: return "no Cup";
	case 2: return "not the gate's Cup";
	case 3: return "not a user32 Cup";
	case 4: return "no gate page";
	case 5: return "not a 32-bit frame";
	case 6: return "the EIP is not after an int 0x80 in the page";
	case 7: return "the gate page has no kernel window";
	case 8: return "the bytes are not the kernel's";
	case 9: return "the slot has no selector: nothing was dispatched";
	case 10: return "an argument could not be read from the program's stack";
	default: return "?";
	}
}

bool w32_gate_compat_last(unsigned *eip, unsigned *cs, unsigned *eflags, unsigned *esp,
			  unsigned *ss)
{
	if (!gate32_last_seen)
		return false;
	if (eip)
		*eip = (unsigned)gate32_last.eip;
	if (cs)
		*cs = (unsigned)gate32_last.cs;
	if (eflags)
		*eflags = (unsigned)gate32_last.eflags;
	if (esp)
		*esp = (unsigned)gate32_last.esp;
	if (ss)
		*ss = (unsigned)gate32_last.ss;
	return true;
}

/* The bytes of one 32-bit entry. `int 0x80` then `ret`: the return value is in eax, because a
 * compat-mode interrupt does not save the general registers, so what the handler leaves in rax is
 * what the program finds in eax. */
static size_t gate_entry32_bytes(uint8_t *code, size_t cap)
{
	if (cap < GATE_STRIDE)
		return 0;
	memset(code, 0x90, GATE_STRIDE);
	code[0] = 0xCD;
	code[1] = 0x80;
	code[2] = 0xC3;
	return 3;
}

/* Write one 32-bit entry and return its address. The binding is the slot: the entry is three
 * bytes of code with no number in it, and the number the gate acts on comes from the slot the
 * return EIP lands in, which is a slot the kernel wrote. */
uint64_t w32_gate_thunk32(const char *module, size_t mod_len, const char *fn, size_t fn_len)
{
	char d[32], f[48];
	if (!gate_cup || !gate_cup->gate_va || gate_slot_count >= gate_cup->gate_slots)
		return 0;
	if (mod_len == 0 || mod_len >= sizeof(d) || fn_len == 0 || fn_len >= sizeof(f))
		return 0;
	for (size_t i = 0; i < mod_len; i++)
		d[i] = (module[i] >= 'A' && module[i] <= 'Z') ? (char)(module[i] + 32) : module[i];
	d[mod_len] = '\0';
	memcpy(f, fn, fn_len);
	f[fn_len] = '\0';
	unsigned idx = gate_index(d, f);
	if (!idx)
		return 0;
	uint8_t code[GATE_STRIDE];
	if (!gate_entry32_bytes(code, sizeof code))
		return 0;
	unsigned slot = gate_slot_count;
	uint64_t va = gate_cup->gate_va + (uint64_t)slot * GATE_STRIDE;
	uint8_t *p = vmm_window(&gate_cup->space, va, NULL);
	if (!p)
		return 0;
	memcpy(p, code, sizeof code);
	gate_slot_sel[slot] = idx;
	gate_slot_disp[slot] = false;
	gate_slot_count++;
	return va;
}

/* ---------------------------------------------------------------- the callback */
/*
 * The gate in the other direction: the kernel calling a program's own function, for the CRT's
 * initialisers and for the handlers a program registers to run at exit.
 *
 * A function pointer is an address the program supplied, so it gets the treatment every other
 * program-supplied address gets, and one more:
 *   1. the address must be in the Cup's own tables, present, user, and executable - not merely
 *      non-zero, and not inside the gate page, which is the kernel's code in the program's space;
 *   2. the return is a slot the kernel wrote, pushed onto the program's stack before the callback
 *      runs, so the program's `ret` comes back through the same 0x80 entry and the same checks
 *      every other call uses. The kernel does not wait on a promise to return;
 *   3. the callback runs on a stack of the kernel's own, because an interrupt taken while it runs
 *      would otherwise push over the frames of the interrupt that called it;
 *   4. a callback that faults kills the Cup, and the kernel carries on - there is no loop here
 *      waiting for an answer that cannot arrive;
 *   5. every refusal is counted and named, in its own counters, printed beside the entry counters.
 */
extern uint64_t w32_cb_enter(uint64_t eip, uint64_t esp, uint64_t flags);
extern void w32_cb_return(uint64_t value) __attribute__((noreturn));
extern void tss_set_rsp0(uint64_t top);
extern uint64_t tss_get_rsp0(void);

/* The stub's own state: where the kernel was when it left, the stack the callback runs on, and
 * what the program left in eax. */
uint64_t w32_cb_saved_rsp;
uint64_t w32_cb_stack_top;
uint64_t w32_compat_rax;

static uint8_t cb_stack[8192] __attribute__((aligned(16)));

static struct {
	struct cup *cup;
	uint64_t ret_va;
	bool in_callback;
	uint64_t value;
	unsigned taken;
	unsigned refused;                 /* all refusals, for the total */
	unsigned why;                     /* the last one, by code below */
} cb;

/* Why a callback was refused. A refusal that is not named is a callback that silently did not
 * happen, which is how a program that needed its initialiser runs with half its state set up. */
static const char *cb_why_name(unsigned why)
{
	switch (why) {
	case 0: return "none";
	case 1: return "the address is zero";
	case 2: return "the address is not the Cup's present, user, executable memory";
	case 3: return "the address is inside the gate page, which is the kernel's code";
	case 4: return "this Cup is not a 32-bit program, and the callback return is a 32-bit entry";
	case 5: return "a callback was already outstanding: callbacks do not nest";
	case 6: return "the return slot's bytes are not the kernel's";
	case 7: return "the return came from a Cup the callback does not belong to";
	default: return "?";
	}
}

static void cb_refuse(unsigned why)
{
	cb.refused++;
	cb.why = why;
}

/* The return slot: one entry of the gate page that holds `int 0x80` and nothing else, written the
 * same way every other entry is, so the program's return is checked against bytes the kernel put
 * there. It is placed once, when the first callback is asked for. */
static bool cb_place_slot(struct cup *c)
{
	if (cb.ret_va && cb.cup == c)
		return true;
	if (!c || !c->user32 || !c->gate_va || !c->gate_slots)
		return false;
	if (gate_slot_count >= c->gate_slots)
		return false;
	unsigned slot = gate_slot_count;
	uint8_t code[GATE_STRIDE];
	if (!gate_entry32_bytes(code, sizeof code))
		return false;
	uint64_t va = c->gate_va + (uint64_t)slot * GATE_STRIDE;
	uint8_t *p = vmm_window(&c->space, va, NULL);
	if (!p)
		return false;
	memcpy(p, code, sizeof code);
	gate_slot_sel[slot] = 0;              /* not a binding: this slot only returns */
	gate_slot_disp[slot] = false;
	gate_slot_count++;
	cb.cup = c;
	cb.ret_va = va;
	w32_cb_stack_top = (uint64_t)(uintptr_t)(cb_stack + sizeof cb_stack);
	return true;
}

/* Rule 1: the address the program handed over. */
static bool cb_target_ok(struct cup *c, uint64_t va)
{
	if (va == 0) {
		cb_refuse(1);
		return false;
	}
	if (c->gate_va && va >= c->gate_va &&
	    va < c->gate_va + (uint64_t)c->gate_slots * GATE_STRIDE) {
		cb_refuse(3);
		return false;
	}
	uint64_t pa = 0, flags = 0;
	if (!vmm_translate(&c->space, va & ~(uint64_t)0xFFF, &pa, &flags) ||
	    !(flags & VM_P) || !(flags & VM_U) || (flags & VM_NX)) {
		cb_refuse(2);
		return false;
	}
	return true;
}

/* Call one function in the program. Returns what it left in eax, or 0 when the call was refused -
 * `w32_callback_last_refused()` says which, and the counters say how many. */
uint64_t w32_callback_call(struct cup *c, uint64_t target)
{
#ifdef HOST_TEST
	/* A host test has no ring 3 and no gate: a callback there would be a call into the test's
	 * own memory dressed up as one, which is the sort of thing that passes and means nothing. */
	(void)c;
	(void)target;
	return 0;
#else
	if (!c) {
		cb_refuse(1);
		return 0;
	}
	if (!c->user32) {
		cb_refuse(4);
		return 0;
	}
	if (cb.in_callback) {
		cb_refuse(5);
		return 0;
	}
	if (!cb_place_slot(c)) {
		cb_refuse(4);
		return 0;
	}
	if (!cb_target_ok(c, target))
		return 0;
	/* Rule 2: the return address is the slot the kernel wrote, pushed on the program's own stack,
	 * so the callback's `ret` lands in the gate and comes back through it. */
	uint64_t esp = (uint32_t)gate32_last.esp;
	if (esp < 4) {
		cb_refuse(2);
		return 0;
	}
	esp -= 4;
	uint32_t ret32 = (uint32_t)cb.ret_va;
	if (!w32_user_copy_out(esp, &ret32, sizeof ret32)) {
		cb_refuse(2);
		return 0;
	}
	cb.in_callback = true;
	cb.taken++;
	/* Rule 3: the callback gets a stack of the kernel's own, so an interrupt taken while it runs
	 * cannot push over the frames of the interrupt that is calling it. */
	uint64_t outer = tss_get_rsp0();
	tss_set_rsp0(w32_cb_stack_top);
	uint64_t v = w32_cb_enter(target, esp, 0x202);
	tss_set_rsp0(outer);
	cb.in_callback = false;
	cb.value = v;
	return v;
#endif
}

unsigned w32_callback_last_refused(void)
{
	return cb.why;
}

void w32_callback_counts(unsigned *taken, unsigned *refused, const char **why)
{
	if (taken)
		*taken = cb.taken;
	if (refused)
		*refused = cb.refused;
	if (why)
		*why = cb_why_name(cb.why);
}

void w32_callback_print(void)
{
#ifdef HOST_TEST
	return;
#else
	kprintf("       gate: callbacks %u taken, %u refused (last: %s)\n", cb.taken, cb.refused,
		cb_why_name(cb.why));
#endif
}

extern uint64_t w32_compat_rax;

static uint64_t gate_compat_dispatch(struct cup *c, struct compat_frame *f)
{
	if (!c) {
		gate32_why = 1;
		gate32_refused_page++;
		return 0;
	}
	if (c != gate_cup) {
		gate32_why = 2;
		gate32_refused_page++;
		return 0;
	}
	if (!c->user32) {
		gate32_why = 3;
		gate32_refused_page++;
		return 0;
	}
	if (!c->gate_va) {
		gate32_why = 4;
		gate32_refused_page++;
		return 0;
	}
	if (f->cs != SEL_USER_CS32_3) {           /* the frame must be a 32-bit program's */
		gate32_why = 5;
		gate32_refused_page++;
		return 0;
	}
	if (f->eip < 2) {
		gate32_why = 6;
		gate32_refused_page++;
		return 0;
	}
	uint64_t at = (uint64_t)f->eip - 2;
	uint64_t end = c->gate_va + (uint64_t)gate_slot_count * GATE_STRIDE;
	if (at < c->gate_va || at >= end) {
		gate32_why = 6;
		gate32_refused_page++;
		return 0;
	}
	/* The callback's return, before anything else looks at the slot: it is a slot the kernel
	 * wrote for this purpose, and what comes back is the program's eax. */
	if (cb.in_callback && cb.cup == c && at == cb.ret_va) {
		uint8_t want[GATE_STRIDE], have[GATE_STRIDE];
		if (!gate_entry32_bytes(want, sizeof want)) {
			cb_refuse(6);
			gate32_refused_bytes++;
			return 0;
		}
		uint8_t *rp = vmm_window(&c->space, at, NULL);
		if (!rp) {
			cb_refuse(6);
			gate32_refused_page++;
			return 0;
		}
		memcpy(have, rp, sizeof have);
		if (memcmp(want, have, sizeof have)) {
			cb_refuse(6);
			gate32_refused_bytes++;
			gate32_why = 8;
			return 0;
		}
		gate32_why = 0;
		/* Back to the kernel code that made the call, with what the program left in eax. This
		 * does not return: the frames below belong to the interrupt that called the callback,
		 * and they are done with. */
		w32_cb_return(w32_compat_rax);
	}
	unsigned slot = (unsigned)((at - c->gate_va) / GATE_STRIDE);
	uint8_t want[GATE_STRIDE], have[GATE_STRIDE];
	if (!gate_entry32_bytes(want, sizeof want)) {
		gate32_refused_bytes++;
		return 0;
	}
	uint8_t *p = vmm_window(&c->space, at, NULL);
	if (!p) {
		gate32_why = 7;
		gate32_refused_page++;
		return 0;
	}
	memcpy(have, p, sizeof have);
	if (memcmp(want, have, sizeof have) != 0) {
		gate32_why = 8;
		gate32_refused_bytes++;
		return 0;
	}
	gate32_why = 0;
	gate32_accepted++;
	/* The binding is the slot the kernel wrote, and the arguments are where a 32-bit stdcall
	 * leaves them: the return address at esp, then four-byte arguments. The first four go where
	 * the 64-bit entry puts rcx..r9. Arguments past four are a named gap: no 32-bit caller of
	 * the gate uses one yet, and inventing a stack convention before there is a caller is how
	 * two conventions end up disagreeing about the same frame. */
	uint64_t a[4] = { 0, 0, 0, 0 };
	for (unsigned k = 0; k < 4; k++) {
		uint32_t v = 0;
		if (!cup_copy_in(c, &v, (uint64_t)(uint32_t)f->esp + 4u + 4u * k, sizeof v)) {
			/* An argument the kernel cannot read is not a zero argument. Dispatching with
			 * a[0] still 0 is how ExitProcess(1) became "exited (code 0)": the frame's
			 * stack was outside the Cup's ranges, the read failed, and the call went out
			 * with a number nobody gave it. Refused and named instead. */
			gate32_why = 10;
			gate32_refused_bytes++;
			return 0;
		}
		a[k] = v;
	}
	/* A slot with no selector is a call nothing can answer. Dispatching it as selector 0 would
	 * return a zero that looks like the function's own answer, which is the stub-that-lies shape
	 * this gate exists to rule out; so it is refused, counted, and named. */
	if (gate_slot_sel[slot] == 0) {
		gate32_why = 9;
		gate32_refused_sel++;
		return 0;
	}
	return w32_gate_call(gate_slot_sel[slot], a[0], a[1], a[2], a[3], 0);
}

uint64_t w32_gate_compat(struct compat_frame *f)
{
	gate32_last = *f;
	gate32_last_seen = true;
	return gate_compat_dispatch(cup_current(), f);
}

/* The zero-selector refusal, shown rather than argued. The state it guards cannot be reached by a
 * well-formed image - every slot the loader writes has a selector - so no boot would ever print
 * it, and a guard nothing exercises is a claim. This puts a slot's selector to zero, hands the
 * gate a frame it would otherwise accept, and expects the refusal; then it puts the slot back and
 * discounts its own refusal, so the counters a boot prints stay the program's calls. */
bool w32_gate_compat_selfcheck(struct cup *c, char *why, size_t cap)
{
	unsigned sa = gate32_accepted, sp = gate32_refused_page, sb = gate32_refused_bytes,
		 ss = gate32_refused_sel, swhy = gate32_why;
	struct compat_frame slast = gate32_last;
	bool slast_seen = gate32_last_seen;
	bool ok = true;
	if (!c || !c->gate_va || !gate_slot_count || !c->stack_top) {
		ksnprintf(why, cap, "no 32-bit entry to check");
		return false;
	}
	struct compat_frame f;
	memset(&f, 0, sizeof f);
	f.cs = SEL_USER_CS32_3;
	f.ss = SEL_USER_DS3;
	f.eflags = 0x202;
	f.eip = (uint32_t)(c->gate_va + 2);      /* the byte after the entry's int 0x80 */
	f.esp = (uint32_t)(c->stack_top - 32);   /* readable: the frame's arguments are read */
	unsigned keep = gate_slot_sel[0];
	gate_slot_sel[0] = 0;
	uint64_t v = gate_compat_dispatch(c, &f);
	if (gate32_why != 9) {
		ksnprintf(why, cap, "a slot with no selector was not refused: reason %u (%s)",
			  gate32_why, w32_gate_compat_why_name(gate32_why));
		ok = false;
	} else if (gate32_refused_sel != ss + 1) {
		ksnprintf(why, cap, "the refusal was not counted");
		ok = false;
	} else if (v != 0) {
		ksnprintf(why, cap, "the refusal answered %#llx instead of zero", (unsigned long long)v);
		ok = false;
	}
	gate_slot_sel[0] = keep;
	gate32_accepted = sa;
	gate32_refused_page = sp;
	gate32_refused_bytes = sb;
	gate32_refused_sel = ss;
	gate32_why = swhy;
	gate32_last = slast;
	gate32_last_seen = slast_seen;
	if (ok)
		ksnprintf(why, cap, "a slot with no selector was refused and counted, and the "
			  "slot was put back");
	return ok;
}

/* The 32-bit entry's own counters, for the boot's line: a reader who sees only the 64-bit ones
 * reads "0 refused" while a 32-bit program is being refused. */
void w32_gate_compat_counts32(unsigned *accepted, unsigned *page, unsigned *bytes, unsigned *sel)
{
	if (accepted)
		*accepted = gate32_accepted;
	if (page)
		*page = gate32_refused_page;
	if (bytes)
		*bytes = gate32_refused_bytes;
	if (sel)
		*sel = gate32_refused_sel;
}

void w32_gate_compat_counts(unsigned *accepted, unsigned *page, unsigned *bytes)
{
	if (accepted)
		*accepted = gate32_accepted;
	if (page)
		*page = gate32_refused_page;
	if (bytes)
		*bytes = gate32_refused_bytes;
}

/* A check of the check, run on the machine rather than argued about: the entry's own RIP is
 * accepted, a RIP one byte off it is refused, a RIP outside the page is refused, and a slot whose
 * bytes the kernel has altered - which a program cannot do, but the kernel can - is refused until
 * it is put back. Every refusal here is counted and then discounted, so the counters a boot prints
 * are the program's calls and not this. */
bool w32_gate_selfcheck(struct cup *c, char *why, size_t cap)
{
	unsigned saved_page = gate_refused_page, saved_bytes = gate_refused_bytes;
	bool ok = true;
	unsigned sel = 0;
	if (!c || !c->gate_va || !gate_slot_count) {
		ksnprintf(why, cap, "no entries to check");
		return false;
	}
	uint64_t va = c->gate_va;
	uint8_t want[GATE_STRIDE];
	memset(want, 0x90, sizeof want);
	size_t n = gate_entry_bytes(W32_SEL_BASE + gate_slot_sel[0], gate_slot_disp[0], want,
				    sizeof want);
	size_t sys = n ? gate_entry_syscall(want, n) : (size_t)-1;
	if (sys == (size_t)-1) {
		ksnprintf(why, cap, "the first entry has no syscall in it");
		return false;
	}
	if (!w32_gate_from_rip(c, va + sys + 2, &sel)) {
		ksnprintf(why, cap, "the entry's own RIP was refused");
		ok = false;
	}
	if (w32_gate_from_rip(c, va + sys + 3, &sel)) {
		ksnprintf(why, cap, "a RIP one byte past the syscall was accepted");
		ok = false;
	}
	if (w32_gate_from_rip(c, c->gate_va + 0x100000, &sel)) {
		ksnprintf(why, cap, "a RIP outside the page was accepted");
		ok = false;
	}
	uint8_t *p = vmm_window(&c->space, va, NULL);
	if (!p) {
		ksnprintf(why, cap, "the entry page is not reachable from the kernel");
		return false;
	}
	uint8_t keep = p[0];
	p[0] = (uint8_t)(keep ^ 0xFF);
	bool altered_refused = !w32_gate_from_rip(c, va + sys + 2, &sel);
	p[0] = keep;
	if (!altered_refused) {
		ksnprintf(why, cap, "an entry whose bytes were altered was accepted");
		ok = false;
	}
	if (!w32_gate_from_rip(c, va + sys + 2, &sel)) {
		ksnprintf(why, cap, "the entry was refused after its bytes were put back");
		ok = false;
	}
	gate_refused_page = saved_page;
	gate_refused_bytes = saved_bytes;
	if (ok)
		ksnprintf(why, cap, "right RIP accepted, one byte off refused, outside refused, "
			  "altered bytes refused");
	return ok;
}

/* The number to act on, taken from the code the syscall came from. False means the call did not
 * come from an entry the kernel wrote, and the caller must refuse it. */
bool w32_gate_from_rip(struct cup *c, uint64_t rip, unsigned *sel)
{
	if (!c || !c->gate_va || rip < c->gate_va ||
	    rip - c->gate_va >= (uint64_t)c->gate_slots * GATE_STRIDE) {
		gate_refused_page++;
		return false;
	}
	unsigned slot = (unsigned)((rip - c->gate_va) / GATE_STRIDE);
	if (slot >= gate_slot_count) {
		gate_refused_page++;               /* inside the page, in a slot nothing filled */
		return false;
	}
	uint64_t va = c->gate_va + (uint64_t)slot * GATE_STRIDE;
	uint8_t want[GATE_STRIDE], have[GATE_STRIDE];
	memset(want, 0x90, sizeof want);
	size_t n = gate_entry_bytes(W32_SEL_BASE + gate_slot_sel[slot], gate_slot_disp[slot],
				    want, sizeof want);
	if (!n || !cup_copy_in(c, have, va, sizeof have) || memcmp(have, want, sizeof have)) {
		gate_refused_bytes++;              /* the slot does not hold the entry it should */
		return false;
	}
	/* And the syscall has to be the one in this entry, not merely somewhere in the slot.
	 * SYSCALL puts the *next* instruction's address in rcx, so the RIP we see is the two
	 * bytes after the syscall instruction itself. */
	size_t sys = gate_entry_syscall(want, n);
	if (sys == (size_t)-1 || rip != va + sys + 2) {
		gate_refused_bytes++;
		return false;
	}
	*sel = gate_slot_sel[slot];
	return true;
}
#endif

size_t w32_stub_hook(const char *module, size_t mod_len, const char *fn, size_t fn_len,
		     uint8_t *code, size_t cap)
{
	char d[32], f[48];
	if (mod_len == 0 || mod_len >= sizeof(d) || fn_len == 0 || fn_len >= sizeof(f))
		return 0;
	for (size_t i = 0; i < mod_len; i++)
		d[i] = (module[i] >= 'A' && module[i] <= 'Z') ? (char)(module[i] + 32) : module[i];
	d[mod_len] = '\0';
	memcpy(f, fn, fn_len);
	f[fn_len] = '\0';
	unsigned idx = gate_index(d, f);
	if (!idx)
		return 0;
	bool disp = !strcmp(d, "user32.dll") && !strcmp(f, "DispatchMessageW");
	const uint8_t *a = disp ? w32_disp_start : w32_stub_start;
	size_t n = (size_t)((disp ? w32_disp_end : w32_stub_end) - a);
	size_t imm = (size_t)((disp ? w32_disp_imm : w32_stub_imm) - a);
	if (n > cap)
		return 0;
	memcpy(code, a, n);
	uint32_t sel = W32_SEL_BASE + (disp ? (uint32_t)BINDING_COUNT + 1u : idx);
	code[imm] = (uint8_t)sel;
	code[imm + 1] = (uint8_t)(sel >> 8);
	code[imm + 2] = (uint8_t)(sel >> 16);
	code[imm + 3] = (uint8_t)(sel >> 24);
	return n;
}

/* Begin / end a ring-3 run. `ok` says whether a user range is the program's; `exit_fn` ends it. */
#ifndef HOST_TEST
/*
 * The window layer's half of the texture upload: the same user-pointer check every pointer an app
 * passes in goes through, then a plain copy. During a syscall the Cup's own page tables are the
 * loaded ones, so the kernel can read the pages it has just validated.
 */
bool glapi_user_read(uint64_t va, void *dst, size_t len)
{
	if (!va || !dst || len == 0)
		return false;
	if (!gate_ok || !gate_ok(va, len))
		return false;
	memcpy(dst, (const void *)(uintptr_t)va, len);
	return true;
}
#endif

void win32_gate_begin(bool (*ok)(uint64_t va, uint64_t len), void (*exit_fn)(int code))
{
	reset_run_state();
	wm_set_message_hook(host_window_message);
	gate_ok = ok;
	gate_exit_fn = exit_fn;
	memset(&last_run, 0, sizeof(last_run));
	current = &last_run;
	in_run = true;                    /* ExitProcess goes through gate_exit_fn, never longjmp */
}

void win32_gate_end(void)
{
	gate_ok = NULL;
	gate_exit_fn = NULL;
	in_run = false;
	gate_scratch_va = 0;
}

bool win32_gate_active(void)
{
	return gate_ok != NULL;
}

void win32_gate_scratch(uint64_t va)
{
	gate_scratch_va = va;
}

/* End the program from inside a call, the way ExitProcess does: the same recorded exit code and
 * the same exit function, so `exit` and `ExitProcess` cannot drift apart. */
uint64_t w32_end_program(uint64_t code)
{
	last_run.exit_code = (int)code;
	last_run.ran = true;
	if (gate_exit_fn)
		gate_exit_fn((int)code);
	return 0;
}

/* The two directions of a copy through a Cup's tables, for modules that need to move a program's
 * bytes but must not follow a program's pointer. One rule, in one place. */
bool w32_user_copy_in(void *dst, uint64_t va, size_t n)
{
	const uint8_t *p = img_at_n(va, n);
	if (!p || !dst)
		return false;
	memcpy(dst, p, n);
	return true;
}

bool w32_user_copy_out(uint64_t va, const void *src, size_t n)
{
	return src && img_put_n(va, src, n);
}

/* One call from a stub. sel is the stub's index; a0..a3 are rcx, rdx, r8, r9; sp points at the
 * program's return address, so its fifth argument is at sp + 40 (return address, then 32 bytes of
 * shadow space). */
uint64_t w32_gate_call(unsigned sel, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
		       uint64_t sp)
{
	if (!gate_ok || sel == 0 || (sel > BINDING_COUNT + 1 && sel < MSVCRT_SEL_BASE))
		return 0;
	if (sel >= MSVCRT_SEL_BASE) {
		uint64_t (*fn)(void) = msvcrt_fn(sel - MSVCRT_SEL_BASE);
		if (!fn)
			return 0;
		typedef uint64_t (*fn4)(uint64_t, uint64_t, uint64_t, uint64_t) __attribute__((ms_abi));
		return ((fn4)(uintptr_t)fn)(a0, a1, a2, a3);
	}
	if (sel == BINDING_COUNT + 1) {
		/* DispatchMessageW's lookup: the window procedure for a window handle */
		struct win32_window *sw = win_by_hwnd(a0);
		return sw ? sw->wndproc : 0;
	}
	const struct win32_binding *b = &bindings[sel - 1];
	/* A file import needs SPARK_CAP_FILE. Provenance is not a capability: a Cup that was started
	 * with the grant can open files, and one that was not cannot, whoever started it. */
	if (!binding_allowed(sel, gate_cup)) {
		gate_cap_refusals++;
		return 0;
	}
	if (b->fn == MSABI_CAST(host_exit_process)) {
		last_run.exit_code = (int)a0;
		last_run.ran = true;
		if (gate_exit_fn)
			gate_exit_fn((int)a0);
		return 0;
	}
	uint64_t st[8] = { 0 };
	for (unsigned k = 0; k < 8; k++) {
		uint8_t *q = img_at_n(sp + 40 + 8u * k, 8);
		if (!q)
			break;
		memcpy(&st[k], q, 8);
	}
	typedef uint64_t (*fn12)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
				 uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t)
		__attribute__((ms_abi));
	if (b->abi != 1)
		return ((fn12)(uintptr_t)b->fn)(a0, a1, a2, a3, st[0], st[1], st[2], st[3], st[4],
						st[5], st[6], st[7]);
	/* A Windows OpenGL function: its first four arguments are floats, so they arrived in
	 * xmm0-xmm3 and the stub spilled them below its return address. They are read back here as
	 * four more arguments, in front of the stack arguments, which is the order the handler's
	 * signature declares them in (kernel/gpu/glapi.h). */
	uint64_t x[4] = { 0, 0, 0, 0 };
	for (unsigned k = 0; k < 4; k++) {
		uint8_t *q = img_at_n(sp - 32 + 8u * k, 8);
		if (!q)
			break;
		memcpy(&x[k], q, 8);
	}
	typedef uint64_t (*fn16)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
				 uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
				 uint64_t, uint64_t, uint64_t, uint64_t) __attribute__((ms_abi));
	uint64_t rv16 = ((fn16)(uintptr_t)b->fn)(a0, a1, a2, a3, x[0], x[1], x[2], x[3], st[0],
						 st[1], st[2], st[3], st[4], st[5], st[6], st[7]);
	return rv16;
}

/* ---- opengl32.dll's window half ---------------------------------------------------------------
 * The GL library knows nothing about windows: it asks for the surface to draw into and tells the
 * window system when a frame is ready. A ring-3 program draws into its window's retained back
 * buffer (the desktop blits it every frame); a ring-0 program draws straight into the surface its
 * window is being painted into, which is where GDI puts its pixels too. */
bool glapi_drawable(uint64_t hwnd, struct gl_drawable *out)
{
	struct win32_window *sw = win_by_hwnd(hwnd);
	if (!sw || !out)
		return false;
	if (sw->back) {
		out->s = &sw->bsurf;
		out->x = 0;
		out->y = 0;
		out->w = sw->bw;
		out->h = sw->bh;
		return true;
	}
	if (paint_surface) {
		out->s = paint_surface;
		out->x = paint_ox;
		out->y = paint_oy;
		out->w = paint_w;
		out->h = paint_h;
		return true;
	}
	return false;
}

void glapi_present(uint64_t hwnd)
{
	/* Both paths are already visible: the back buffer is blitted by the next desktop frame and
	 * the ring-0 surface is the desktop's own. The hook exists so the two stay separable. */
	(void)hwnd;
}

/* A writable page in the program's own address space, for glGetString: a ring-3 program cannot
 * read the kernel's buffer. Zero when the program is not in a Cup. */
uint64_t glapi_scratch(size_t len)
{
	return (gate_scratch_va && len <= 4096) ? gate_scratch_va : 0;
}
