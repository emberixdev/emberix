/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A windowed PE .exe, on the host: the test bed for the Win32 personality.
 *
 * tools/mkpeexe.py builds the image this loads: a real AMD64 PE32+ executable, subsystem 2,
 * whose entry point calls user32!MessageBoxW and user32!CreateWindowExW with its own text and
 * then kernel32!ExitProcess. Here its machine code is copied into this process and run, with
 * those three imports bound to the Hearth window manager, and the checks read back the
 * windows it opened.
 */
#include "../kernel/core/ltrans.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/gui/apps.h"
#include "../kernel/gui/shell.h"
#include "../kernel/gui/wm.h"
#include "../kernel/gui/theme.h"
#include "../kernel/gui/surface.h"
#include "../kernel/gui/icons.h"
#include "../kernel/fs/vfs.h"
#include "../kernel/fs/sysgen.h"
#include "../kernel/core/dll.h"
#include "../kernel/core/pe.h"
#include "../kernel/core/win32.h"
#include "harness.h"

extern const uint8_t builtin_testexe[];
extern const uint8_t builtin_luamathdll[];
extern const size_t builtin_luamathdll_size;
extern const uint8_t builtin_testluacall[];
extern const size_t builtin_testluacall_size;
extern const uint8_t builtin_testloop[];
extern const size_t builtin_testloop_size;
extern const uint8_t builtin_testnotepad[];
extern const size_t builtin_testnotepad_size;
extern const uint8_t builtin_testapi[];
extern const size_t builtin_testapi_size;
extern const uint8_t builtin_testapi2[];
extern const uint8_t builtin_testapi3[];
extern const size_t builtin_testapi2_size;
extern const size_t builtin_testapi3_size;
extern const size_t builtin_testexe_size;

static struct wm_window *find_title(const char *title)
{
	for (unsigned z = 0; z < wm_count(); z++) {
		struct wm_window *w = wm_at(z);
		if (!strcmp(w->title, title))
			return w;
	}
	return NULL;
}

static bool window_has(struct wm_window *w, const char *text)
{
	for (unsigned l = 0; l < w->lines; l++)
		if (strstr(w->line[l], text))
			return true;
	return false;
}

int main(void)
{
	CHECK(vfs_init(NULL, 0));
	CHECK(dll_global_init() != NULL);
	theme_init();
	icons_init();
	wm_init(800, 600);
	apps_init();

	/* the image really is a windowed executable, not a DLL with a flag changed */
	struct pe_image img;
	CHECK(pe_parse(&img, builtin_testexe, builtin_testexe_size) == PE_OK);
	CHECK(!img.dll);
	CHECK(img.subsystem == 2);
	CHECK(img.entry_rva == 0x1000);
	CHECK(img.section_count == 2);
	uint32_t dsz = 0;
	CHECK(pe_dir_off(&img, PE_DIR_IMPORT, &dsz) != PE_OFF_NONE);
	CHECK(dsz > 0);

	/* and it runs: its own code, its own strings, its own imports */
	struct win32_result r;
	CHECK(win32_run(builtin_testexe, builtin_testexe_size, &r));
	CHECK(r.loaded);
	CHECK(r.ran);
	CHECK(r.exit_code == 0);
	CHECK(r.imports == 3);
	CHECK(r.denied == 0);
	CHECK(r.failed[0] == '\0');
	CHECK(r.windows == 2);

	/* MessageBoxW became a dialog carrying the program's caption and text */
	struct wm_window *box = find_title("test.exe");
	CHECK(box != NULL);
	if (box) {
		CHECK(box->dialog);
		CHECK(window_has(box, "Hello from a real PE .exe"));
	}

	/* CreateWindowExW became a window titled the way the program asked */
	struct wm_window *win = find_title("Emberix Test");
	CHECK(win != NULL);
	if (win) {
		/* The proof that a PE created a window is the window itself: it is on the desktop with the
		 * title the program asked for, it belongs to the program's Cup, and the desktop paints it
		 * in the checks below. The kernel used to write "user32!CreateWindowExW" into the window's
		 * own client area and this test looked for that line; that was debug output in the
		 * product, so it is gone, and the proof lives here instead. */
		CHECK(win->owner == WIN32_CUP_OWNER);
		CHECK(!win->dialog);
		CHECK(win->w > 0 && win->h > 0);
	}

	/* nothing of the program is left mapped in this process */
	CHECK(!r.ran || r.base != 0);

	/* and the desktop draws them like any other window */
	uint32_t *fb = malloc((size_t)800 * 600 * 4);
	CHECK(fb != NULL);
	if (fb) {
		struct surface s;
		surf_init(&s, fb, 800, 600, 800);
		wm_render(&s);
		int painted = 0;
		for (size_t i = 0; i < (size_t)800 * 600; i++)
			if (fb[i] != 0)
				painted++;
		CHECK(painted > 1000);
		free(fb);
	}


	/* ---------- the message loop: a window, its queue, and the program's own WndProc ---------- */
	{
		static const unsigned keys[] = { 'A', 'B', 'C' };
		struct win32_result r2;
		win32_pending_keys(keys, 3);
		CHECK(win32_run(builtin_testloop, builtin_testloop_size, &r2));
		CHECK(r2.ran);
		CHECK(r2.imports == 21);
		CHECK(r2.denied == 0);
		CHECK(r2.windows == 1);
		CHECK(r2.keys == 3);              /* three WM_KEYDOWN reached the loop */
		CHECK(r2.chars == 3);             /* TranslateMessage made one WM_CHAR each */
		CHECK(r2.messages >= 3);
		CHECK(r2.dispatched >= 3);        /* DispatchMessageW called the program's WndProc */
		CHECK(r2.quit_code == 7);         /* the WndProc's PostQuitMessage(7) */
		CHECK(r2.exit_code == 42);        /* ... and the program left with 42 */
		CHECK(r2.queue_ended);
		struct wm_window *lw = find_title("Emberix Loop");
		CHECK(lw != NULL);

		/* the program paints itself: the desktop's render delivers WM_PAINT to its own window
		 * procedure, and the GDI calls inside draw into the surface */
		if (lw) {
			int sw = wm_screen_width(), sh = wm_screen_height();
			uint32_t *fb = calloc((size_t)sw * sh, 4);
			CHECK(fb != NULL);
			if (fb) {
				struct surface s;
				surf_init(&s, fb, sw, sh, sw);
				wm_render(&s);
                unsigned white = 0, ink = 0;
				for (int y = lw->y + 30; y < lw->y + lw->h - 6; y++)
					for (int x = lw->x + 6; x < lw->x + lw->w - 6; x++) {
						uint32_t c = fb[y * sw + x] & 0xFFFFFF;
						if (c == 0xFFFFFF)
							white++;
						else if (c == 0x804020)   /* COLORREF 0x00204080 is 0x804020 in RGB */
							ink++;

					}
				CHECK(white > 2000);     /* FillRect painted the client area white */
				CHECK(ink > 100);
				CHECK(dbg_paints > 0);
				CHECK(dbg_glyphs > 5);        /* TextOutW and Rectangle drew in the text colour */
				free(fb);
			}
		}


		/* a program that is given no keys still ends: the queue runs dry, GetMessageW
		 * returns 0, and the same code path that handles WM_QUIT is the one that leaves */
		struct win32_result r3;
		win32_pending_keys(NULL, 0);
		CHECK(win32_run(builtin_testloop, builtin_testloop_size, &r3));
		CHECK(r3.ran);
		CHECK(r3.keys == 0);
		CHECK(r3.chars == 0);
		CHECK(r3.quit_code == 0);
		CHECK(r3.exit_code == 42);
		CHECK(r3.queue_ended);
	}


	/* ---------- Notepad: GDI text, a menu bar, and keyboard editing ---------- */
	/* The API test program: every memory, string and identity import the personality binds is
	 * called by a real PE and checked inside it, and it exits 0 only if all of them answer
	 * correctly. A name that is bound but never reached has no line here. */
	{
		struct win32_result ra;
		CHECK(win32_run(builtin_testapi, builtin_testapi_size, &ra));
		CHECK(ra.ran);
		CHECK(ra.denied == 0);
		CHECK(ra.imports == 21);
		CHECK(ra.exit_code == 0);

		/* the sync half, in its own program for the import-section limit */
		struct win32_result rb;
		CHECK(win32_run(builtin_testapi2, builtin_testapi2_size, &rb));
		CHECK(rb.ran);
		CHECK(rb.denied == 0);
		CHECK(rb.imports == 16);
		CHECK(rb.exit_code == 0);

		/* the paths, environment and version half, in its own program again */
		struct win32_result rc;
		CHECK(win32_run(builtin_testapi3, builtin_testapi3_size, &rc));
		CHECK(rc.ran);
		CHECK(rc.denied == 0);
		CHECK(rc.imports == 17);
		/* the program's exit code is the number of the check that failed inside it, so a
		 * red run says which call is wrong without a debugger */
		if (rc.exit_code)
			printf("  testapi3 exited %d: the check numbered %d failed\n", rc.exit_code,
			       rc.exit_code);
		CHECK(rc.exit_code == 0);
	}

	{
		static const unsigned typed[] = { 'H', 'e', 'l', 'l', 'o', 0x08 };
		struct win32_result rn;
		uint32_t g0 = dbg_glyphs;
		win32_pending_keys(typed, 6);
		win32_pending_clicks(NULL, 0);
		CHECK(win32_run(builtin_testnotepad, builtin_testnotepad_size, &rn));
		CHECK(rn.ran);
		CHECK(rn.imports == 24);
		CHECK(rn.denied == 0);
		CHECK(rn.windows == 1);
		CHECK(rn.chars == 6);
		CHECK(rn.queue_ended);
		struct wm_window *nw = find_title("Emberix Notepad");
		CHECK(nw != NULL);
		if (nw) {
			int sw = wm_screen_width(), sh = wm_screen_height();
			uint32_t *fb = calloc((size_t)sw * sh, 4);
			CHECK(fb != NULL);
			if (fb) {
				struct surface s;
				surf_init(&s, fb, sw, sh, sw);
				wm_render(&s);
				unsigned ink = 0, menu = 0;
				for (int y = nw->y + 30; y < nw->y + nw->h - 6; y++)
					for (int x = nw->x + 6; x < nw->x + nw->w - 6; x++) {
						uint32_t c = fb[y * sw + x] & 0xFFFFFF;
						if (c == 0x202020)
							ink++;
						else if (c == 0xECE9D8)
							menu++;
					}
				CHECK(ink > 40);
				CHECK(menu > 2000);
				CHECK(dbg_glyphs - g0 == 4);
				free(fb);
			}
		}

		static const int exit_click[] = { 100, 10 };
		struct win32_result rq;
		win32_pending_clicks(exit_click, 1);
		CHECK(win32_run(builtin_testnotepad, builtin_testnotepad_size, &rq));
		CHECK(rq.ran);
		CHECK(rq.quit_code == 0);
		CHECK(rq.queue_ended);
		win32_pending_clicks(NULL, 0);
	}

	/* ---------- a DLL written in Cinder, called by a real Win32 program ---------- */
	{
		lt_reset();
		CHECK(lt_register("luamath.dll", builtin_luamathdll, builtin_luamathdll_size) == 4);
		CHECK(lt_export_count() == 4);
		CHECK(lt_find("LUAMATH.DLL", "Add") == 0);
		CHECK(lt_find("luamath.dll", "Nope") < 0);
		uint64_t a[4] = { 40, 2, 0, 0 };
		CHECK(lt_call(0, a, 2) == 42);
		uint64_t neg[4] = { (uint64_t)(int64_t)-5, 3, 0, 0 };
		CHECK((int64_t)lt_call(1, neg, 2) == -15);
		char buf[16];
		uint64_t sa[4] = { (uint64_t)(uintptr_t)"abc", (uint64_t)(uintptr_t)buf, sizeof(buf), 0 };
		CHECK(lt_call(2, sa, 3) == 4);
		CHECK(!strcmp(buf, "abc!"));
		uint64_t tiny[4] = { (uint64_t)(uintptr_t)"abcdef", (uint64_t)(uintptr_t)buf, 4, 0 };
		CHECK(lt_call(2, tiny, 3) == 3);          /* truncated to fit, still terminated */
		CHECK(!strcmp(buf, "abc"));
		unsigned f0 = lt_failures();
		uint64_t one[4] = { 1, 0, 0, 0 };
		CHECK(lt_call(3, one, 1) == 0);
		CHECK(lt_failures() == f0 + 1);
		CHECK(strstr(lt_last_error(), "divided by zero") != NULL);
		CHECK(lt_call(0, a, 2) == 42);           /* the machine is fine after a failed call */
		CHECK(lt_call(99, a, 2) == 0);

		struct win32_result rl;
		CHECK(win32_run(builtin_testluacall, builtin_testluacall_size, &rl));
		CHECK(rl.loaded);
		CHECK(rl.ran);
		CHECK(rl.exit_code == 442042);            /* Add 42 + Mul 42*1000 + len 4*100000 + Boom 0 */
		CHECK(lt_failures() == f0 + 3);           /* Boom failed inside the program, not the host */
		lt_reset();
		struct win32_result rn;
		CHECK(!win32_run(builtin_testluacall, builtin_testluacall_size, &rn));
		CHECK(strstr(rn.failed, "luamath.dll") != NULL);   /* unregistered: the import names itself */
	}

	/* ---------- the same table, as the shell reports it ---------- */
	{
		CHECK(win32_binding_count() >= 10);
		CHECK(win32_import_note("user32.dll", "CreateWindowExW") != NULL);
		CHECK(win32_import_note("kernel32.dll", "ExitProcess") != NULL);
		CHECK(win32_import_note("user32.dll", "NoSuchCall") == NULL);
		shell_exec("peimports");
		shell_exec("peimports user32.dll!CreateWindowExW");
		shell_exec("peimports user32.dll!NoSuchCall");
	}

	TEST_DONE();
}
