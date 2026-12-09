/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Win32 personality: what happens to a windowed .exe.
 *
 * Two paths, and the docs say plainly which is which.
 *
 *   win32_load()  the kernel's path. Parse the image, map it into a fresh address space with
 *                 the loader's real thunks (route / synthesize / deny), and report what it
 *                 found. It does not run the code: the thunks end in `syscall`, and there is
 *                 no ring-3 syscall gate for a program's imports yet, so the image is
 *                 unmapped again and the report says so.
 *
 *   win32_run()   the test bed's path, host builds only. The image's own machine code is
 *                 copied into this process and executed with its imports bound to the
 *                 Hearth window manager: MessageBoxW raises a dialog, CreateWindowExW opens
 *                 a window, ExitProcess ends the run. This is the part that proves the image
 *                 is a real program and not a description of one.
 */
#ifndef CORE_WIN32_H
#define CORE_WIN32_H

#include <emberix/types.h>

struct win32_result {
	bool loaded;              /* the image parsed, mapped and resolved its imports */
	uint64_t base;            /* where it was mapped (load) or copied (run) */
	uint64_t entry;           /* the entry point's address */
	uint32_t imports;         /* imported functions resolved */
	uint32_t denied;          /* of those, the ones the personality refuses */
	uint32_t thunks;
	uint32_t relocations;
	bool ran;                 /* win32_run only: the entry point was called */
	int exit_code;            /* what ExitProcess was given */
	uint32_t windows;         /* windows the program asked the personality to open */
	uint32_t messages;        /* messages GetMessageW handed the program */
	uint32_t dispatched;      /* messages DispatchMessageW handed to a window procedure */
	uint32_t keys;            /* WM_KEYDOWN messages delivered */
	uint32_t chars;           /* WM_CHAR messages TranslateMessage produced */
	uint32_t paints;            /* WM_PAINT deliveries */
	uint32_t glyphs;           /* characters GDI actually drew */
	uint32_t quit_code;       /* what PostQuitMessage was given */
	bool queue_ended;         /* GetMessageW returned 0 because nothing was left */
	char failed[64];          /* "user32.dll!CreateWindowExW" when something did not resolve */
};

struct win32_import_check {
	unsigned declared, resolved, unresolved;
	char first_missing[64];   /* "gdi32.dll!TextOutW": the first import the registry cannot answer */
};
/* Ask the DLL registry about every import of an image, in both builds. False when it cannot parse. */
bool win32_check_imports(const uint8_t *image, size_t size, struct win32_import_check *out);

/* The kernel's path: load, resolve, report, unmap. */
#define WIN32_CUP_OWNER 0x57494e33u   /* the window-manager owner id of a Win32 program's windows */
bool win32_load(const uint8_t *image, size_t size, struct win32_result *out);

#ifndef HOST_TEST
/*
 * The kernel's second path: map the image into a Cup at USER_BASE with its pages user
 * accessible, its imports turned into `syscall` thunks, and enter ring 3 on its entry point on
 * the Cup's own thread, so the desktop keeps drawing while the program runs. False + a reason in
 * `why` when it never got that far.
 */
bool win32_start_in_cup(const uint8_t *image, size_t size, const char *path, char *why,
			 size_t whycap);

/* The gate's own check that a Win32 import answers to its capability: a file import is refused to
 * a Cup without SPARK_CAP_FILE, and allowed to one with it. Run before every program starts. */
bool w32_gate_cap_selfcheck(char *why, size_t whycap);
/* The line the program about to start was given: GetCommandLineA answers with it, and
 * win32_paths_reset() clears it, so no run inherits another's. */
void win32_set_cmdline(const char *line);
/* the loader's half: apply the line the shell named, once the new run has been reset */
void win32_cmdline_begin(void);
/* True once, when the program started by win32_start_in_cup has left: *exit_code is what it
 * exited with, and *faulted says whether it faulted instead of exiting. */
bool win32_exe_finished(int *exit_code, bool *faulted);
#endif

extern uint32_t dbg_paints, dbg_glyphs;
#ifdef HOST_TEST
/* Eight bytes of the last run's image at an RVA: how a test reads a program's data after its
 * loop has ended. Debug aid only. */
uint64_t win32_dbg_peek(uint32_t rva);
#endif
/* Run the program's own code with the personality behind its imports. */
bool win32_run(const uint8_t *image, size_t size, struct win32_result *out);
/* Keys to hand the program's window when its queue runs dry: the test bed's stand-in for a
 * person at the keyboard. Cleared by the next win32_run(). */
void win32_pending_keys(const unsigned *vks, unsigned count);
/* Clicks to hand the program's window when its queue runs dry, as x, y pairs in content
 * coordinates: the pointer's counterpart of win32_pending_keys(). */
void win32_pending_clicks(const int *xy, unsigned count);
void win32_stop(void);
/* Deliver what is queued for a program's window after its entry point returned (clicks reach it
 * through the window manager's hook), and type a character into it. */
void win32_pump(void);
/* The per-site counters for the gate's converted pointer sites, printed at the end of a boot. */
void win32_gate_sites_print(void);

/* The 32-bit entry: the handler the compat stub calls, and its counters, so a boot prints the
 * counted refusals beside the 64-bit ones instead of reporting an absence. */
struct compat_frame;
uint64_t w32_gate_compat(struct compat_frame *f);
void w32_gate_compat_counts(unsigned *accepted, unsigned *page, unsigned *bytes);
struct cup;
bool w32_gate_compat_selfcheck(struct cup *c, char *why, size_t cap);
/* The same for the 32-bit entry, plus the slots refused because the kernel never wrote a selector
 * into them. */
void w32_gate_compat_counts32(unsigned *accepted, unsigned *page, unsigned *bytes, unsigned *sel);
/* Why the last 32-bit entry was refused: see the codes in win32.c. 0 means it was accepted. */
unsigned w32_gate_compat_why(void);
/* The same reason as words, so a boot log names the check instead of printing a number nobody
 * can read without the source. */
const char *w32_gate_compat_why_name(unsigned why);
/* The frame the handler last saw: eip, cs, eflags, esp, ss. False when no 32-bit entry has been
 * taken yet. A refusal that prints its count and not its frame leaves the reader guessing which
 * field was wrong. */
bool w32_gate_compat_last(unsigned *eip, unsigned *cs, unsigned *eflags, unsigned *esp,
			  unsigned *ss);
struct cup;

/* The callback: the kernel calling one of the program's own functions, for the CRT's initialisers
 * and for the handlers a program registers to run at exit. The address is checked against the
 * Cup's tables first, the return comes back through a slot the kernel wrote, and every refusal is
 * counted and named. */
uint64_t w32_callback_call(struct cup *c, uint64_t target);
unsigned w32_callback_last_refused(void);
void w32_callback_counts(unsigned *taken, unsigned *refused, const char **why);
void w32_callback_print(void);

/* Write one 32-bit entry into the Cup's gate page; its address, or 0. */
uint64_t w32_gate_thunk32(const char *module, size_t mod_len, const char *fn, size_t fn_len);
bool win32_type(unsigned ch);

/* What each import of the personality becomes: the note for a name, and the whole table for the
 * shell's `peimports` command. NULL / 0 when the name is not bound. */
const char *win32_import_note(const char *dll, const char *name);
unsigned win32_binding_count(void);
const char *win32_binding_dll(unsigned i);
const char *win32_binding_name(unsigned i);
const char *win32_binding_note(unsigned i);

/* Post a WM_KEYDOWN to the window a running program owns. The kernel's keyboard route calls
 * this for the focused Win32 window; the test bed calls it through win32_pending_keys(). */
/* The ring-3 gate: stubs for a Cup's imports, and the call from a stub (see core/win32.c). */
size_t w32_stub_hook(const char *module, size_t mod_len, const char *fn, size_t fn_len,
		     uint8_t *code, size_t cap);
void win32_gate_begin(bool (*ok)(uint64_t va, uint64_t len), void (*exit_fn)(int code));

#ifndef HOST_TEST
struct cup;
/* The gate's entry page: the loader asks for a slot per import and writes the address it is given
 * into the IAT; the gate takes the call number from the RIP a syscall came from. */
void win32_gate_cup(struct cup *c);
uint64_t w32_gate_thunk(const char *module, size_t mod_len, const char *fn, size_t fn_len);
bool w32_gate_from_rip(struct cup *c, uint64_t rip, unsigned *sel);
bool w32_gate_selfcheck(struct cup *c, char *why, size_t cap);
#endif
void win32_gate_end(void);
bool win32_gate_active(void);
/* The page in the program's own space glGetString writes into; 0 when it has none. */
void win32_gate_scratch(uint64_t va);
uint64_t w32_gate_call(unsigned sel, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
		       uint64_t sp);

/* The current directory and command line belong to a run, not to the system. */
void win32_paths_reset(void);

bool win32_post_key(uint64_t hwnd, unsigned vk, uint64_t lparam);

#ifdef HOST_TEST
/* Debug aids: what the last win32_run() bound, and what an import slot holds in the mapped image. */
unsigned win32_dbg_bind_count(void);
uint32_t win32_dbg_bind_rva(unsigned i);
uint64_t win32_dbg_bind_thunk(unsigned i);
const char *win32_dbg_bind_name(unsigned i);
uint64_t win32_dbg_slot(uint32_t rva);
#endif

#endif
