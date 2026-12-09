/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The desktop's apps, driven one key at a time on the host.
 *
 * This is the layer above the window manager: the shell and its commands, the file manager,
 * the text editor, the image viewer, the settings window and the dialogs. Each one is opened,
 * typed into, and read back through the same functions the kernel calls, so what is checked
 * here is what the user would see, not a mock of it.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/gui/apps.h"
#include "../kernel/gui/glapp.h"
#include "../kernel/gui/vkapp.h"
#include "../kernel/gui/smoke.h"
#include "../kernel/core/win32.h"
#include "../kernel/gpu/gl.h"
#include "../kernel/gui/startmenu.h"
#include "../kernel/gui/shell.h"
#include "../kernel/gui/theme.h"
#include "../kernel/gui/wm.h"
#include "../kernel/fs/vfs.h"
#include "../kernel/core/ntver.h"
#include "../kernel/core/reg.h"
#include "../kernel/core/dll.h"
#include "../kernel/image/image.h"
#include <emberix/version.h>
#include "harness.h"

/* The last line the kernel logged, from tests/hoststubs.c, and the two seams win32.c offers the
 * host build: what it believes a window is, and the growth rule on a window built for the test. */
extern char host_log_last[];
int win32_test_window_id(void);
void win32_test_window_size(int *cw, int *ch, int *bw, int *bh);
bool win32_test_grow_keeps(int from_w, int from_h, int to_w, int to_h);
bool win32_test_client_rect(int32_t r[4]);
bool win32_test_grow(int from_w, int from_h, int to_w, int to_h, int *out_w, int *out_h);

extern const uint8_t builtin_img_logo_bmp[];
extern const size_t builtin_img_logo_bmp_size;
extern const uint8_t builtin_img_ember_png[];
extern const size_t builtin_img_ember_png_size;
extern const uint8_t builtin_testdll[];
extern const uint8_t builtin_testreg[];
extern const size_t builtin_testreg_size;
extern const size_t builtin_testdll_size;
extern const uint8_t builtin_cinderlights[];
extern const size_t builtin_cinderlights_size;
extern const uint8_t builtin_cinderdemo[], builtin_cinderhello[], builtin_cindermany[];
extern const size_t builtin_cinderdemo_size, builtin_cinderhello_size, builtin_cindermany_size;

static bool win_has(int id, const char *needle)
{
	struct wm_window *w = wm_find(id);
	if (!w)
		return false;
	for (unsigned i = 0; i < w->lines; i++)
		if (strstr(w->line[i], needle))
			return true;
	return false;
}

/* The shell wraps what it prints at the window's width, so a long report is two lines. This
 * finds the line holding `head` and checks the line after it holds `tail`, which is what makes
 * the check about the program's report and not about the echoed command above it. */
static bool win_wraps(int id, const char *head, const char *tail)
{
	struct wm_window *w = wm_find(id);
	if (!w)
		return false;
	for (unsigned i = 0; i + 1 < w->lines; i++)
		if (strstr(w->line[i], head) && strstr(w->line[i + 1], tail))
			return true;
	return false;
}

static void type_line(const char *s)
{
	for (const char *p = s; *p; p++)
		shell_key(*p);
	shell_special(GUI_KEY_ENTER);
}

static void close_dialogs(void)
{
	for (unsigned i = 0; i < apps_count(); i++) {
		struct app *a = apps_at(i);
		if (a->kind == APP_DIALOG) {
			int id = a->win;
			app_special(a, GUI_KEY_ENTER);
			apps_window_closed(id);
		}
	}
}

static void close_window(struct app *a)
{
	int id = a->win;
	wm_close(id);
	apps_window_closed(id);
}

int main(void)
{
	struct vfs_embed list[3];
	list[0].path = "/Media/logo.bmp";
	list[0].data = builtin_img_logo_bmp;
	list[0].size = builtin_img_logo_bmp_size;
	list[1].path = "/Media/ember.png";
	list[1].data = builtin_img_ember_png;
	list[1].size = builtin_img_ember_png_size;
	list[2].path = "/Apps/hello.exe";
	list[2].data = builtin_testdll;
	list[2].size = builtin_testdll_size;
	CHECK(vfs_init(list, 3));
	int home = vfs_ensure_dir("/Home");
	int sys = vfs_ensure_dir("/System");
	CHECK(home > 0 && sys > 0);
	CHECK(dll_global_init() != NULL);

	wm_init(800, 600);
	apps_init();
	CHECK(apps_count() == 0);
	CHECK(wm_count() == 0);

	/* ---------- the shell opens and answers ---------- */
	shell_start();
	int sh = shell_window();
	CHECK(sh > 0);
	CHECK(wm_count() == 1);
	CHECK(wm_focused() && wm_focused()->id == sh);
	CHECK(win_has(sh, "Hearth shell"));

	type_line("ver");
	CHECK(win_has(sh, "Emberix " EMBERIX_VERSION));
	CHECK(win_has(sh, "NT 10.0 build 26100"));

	type_line("help");
	CHECK(win_has(sh, "resolve <dll> <function>"));

	type_line("echo hello there");
	CHECK(win_has(sh, "hello there"));

	/* ---------- the shell as a shell: pipes, redirection, variables, aliases, scripts ---------- */
	type_line("echo one two three | wc");
	CHECK(win_has(sh, "1 lines, 3 words, 14 bytes"));

	/* > makes a file, >> adds to it, and a pipe carries the text on */
	type_line("echo keep me > /Home/pipe.txt");
	CHECK(vfs_find("/Home/pipe.txt") > 0);
	type_line("cat /Home/pipe.txt");
	CHECK(win_has(sh, "keep me"));
	type_line("echo and me >> /Home/pipe.txt");
	type_line("wc /Home/pipe.txt");
	CHECK(win_has(sh, "2 lines, 4 words, 15 bytes"));
	type_line("cat /Home/pipe.txt | wc");
	CHECK(win_has(sh, "2 lines, 4 words, 15 bytes"));
	type_line("cat /Home/pipe.txt | grep keep");
	CHECK(win_has(sh, "keep me"));
	type_line("grep and /Home/pipe.txt");
	CHECK(win_has(sh, "and me"));

	/* a variable, both spellings, and what an unset name does */
	type_line("X=42");
	type_line("echo value $X");
	CHECK(win_has(sh, "value 42"));
	type_line("echo brace ${X}.");
	CHECK(win_has(sh, "brace 42."));
	type_line("set");
	CHECK(win_has(sh, "X=42"));
	type_line("unset X");
	type_line("echo still $X");
	CHECK(win_has(sh, "still $X"));      /* an unset name is left as written, not blanked */

	/* an alias replaces the command word and keeps the arguments */
	type_line("alias hi=echo");
	type_line("hi aliasworks");
	CHECK(win_has(sh, "aliasworks"));
	type_line("alias");
	CHECK(win_has(sh, "hi=echo"));
	type_line("unalias hi");
	type_line("hi aliasworks");
	CHECK(win_has(sh, "no such command: hi"));
	close_dialogs();

	/* a script: two lines written to a file, then run line by line */
	type_line("echo Y=7 > /Home/script.sh");
	type_line("echo echo Y is $Y >> /Home/script.sh");
	type_line("source /Home/script.sh");
	CHECK(win_has(sh, "Y is 7"));
	type_line("echo after $Y");
	CHECK(win_has(sh, "after 7"));
	/* the script's second line runs once, not once per read */
	{
		struct wm_window *sw = wm_find(sh);
		unsigned hits = 0;
		for (unsigned si = 0; si < sw->lines; si++)
			if (!strcmp(sw->line[si], "Y is 7"))
				hits++;
		CHECK(hits == 1);
	}

	/* a command that is not one still reports itself, through a pipe too */
	type_line("echo nothing | frobnicate");
	CHECK(win_has(sh, "no such command: frobnicate"));
	close_dialogs();

	/* a command that does not exist says so, and raises a dialog */
	type_line("frobnicate");
	CHECK(win_has(sh, "no such command: frobnicate"));
	CHECK(apps_count() == 1);          /* a bad command is reported, not fatal */
	CHECK(wm_count() == 1);

	/* ---------- the version switch ---------- */
	type_line("ntver 10");
	CHECK(ntv_current()->build == 19045);
	CHECK(win_has(sh, "Now reporting Windows 10 22H2"));
	type_line("ntver");
	CHECK(win_has(sh, "Reporting NT 10.0 build 19045"));
	type_line("ntver 95");
	CHECK(ntv_current()->build == 19045);          /* unchanged */
	CHECK(win_has(sh, "ntver: no such version"));
	close_dialogs();
	type_line("ntver 11");
	CHECK(ntv_current()->build == 26100);

	/* ---------- the personality: a named Windows, and the DLL layer answers for it ---------- */
	type_line("personality");
	CHECK(win_has(sh, "Personality: win32"));
	CHECK(win_has(sh, "winxp"));
	CHECK(win_has(sh, "win32-7"));

	/* the default personality has the Vista-era call */
	type_line("resolve kernel32.dll GetTickCount64");
	CHECK(win_has(sh, "GetTickCount64 -> Spark"));

	/* Windows XP did not have it, so the same ask is refused by name, and says why */
	type_line("personality winxp");
	CHECK(win_has(sh, "Now Win32 on Windows XP"));
	CHECK(ntv_current()->major == 5 && ntv_current()->minor == 1);
	type_line("resolve kernel32.dll GetTickCount64");
	CHECK(win_has(sh, "no such export"));
	CHECK(win_has(sh, "arrived in Windows Vista"));
	/* and a call XP did have still resolves */
	type_line("resolve kernel32.dll ReadFile");
	CHECK(win_has(sh, "ReadFile -> Spark"));

	type_line("personality win32");
	CHECK(win_has(sh, "Now Win32 on Windows 11 24H2"));
	CHECK(ntv_current()->build == 26100);
	type_line("ver");
	CHECK(win_has(sh, "Personality win32"));
	type_line("personality nosuchthing");
	CHECK(win_has(sh, "personality: no such personality"));
	close_dialogs();

	/* ---------- listing, the DLL registry, and where an import goes ---------- */
	type_line("ls");
	CHECK(win_has(sh, "/Home:"));
	type_line("dlls");
	CHECK(win_has(sh, "kernel32.dll"));
	type_line("resolve kernel32.dll CreateFileW");
	CHECK(win_has(sh, "kernel32.dll!CreateFileW -> Spark"));
	type_line("resolve kernel32.dll NoSuchFunction");
	CHECK(win_has(sh, "no such export"));
	CHECK(win_has(sh, "error 127"));
	close_dialogs();
	type_line("resolve nosuch.dll Thing");
	CHECK(win_has(sh, "no such library"));
	CHECK(win_has(sh, "error 126"));
	close_dialogs();
	CHECK(apps_count() == 1);

	/* ---------- reading a PE image from the tree ---------- */
	type_line("pe /Apps/hello.exe");
	CHECK(win_has(sh, "/Apps/hello.exe: a DLL"));
	CHECK(win_has(sh, ".text"));
	type_line("pe /nope.exe");
	CHECK(win_has(sh, "pe: no such file"));
	close_dialogs();

	/* ---------- reg is a program, and it gets the line as it was typed ---------- */
	{
		int apps_dir = vfs_ensure_dir("/Apps");
		CHECK(apps_dir >= 0);
		int rgx = vfs_child(apps_dir, "reg.exe");
		if (rgx < 0)
			rgx = vfs_create(apps_dir, "reg.exe");
		CHECK(rgx > 0);
		CHECK(vfs_set_contents(rgx, builtin_testreg, builtin_testreg_size));

		unsigned values_before = reg_count();
		unsigned dock_before = 0;
		bool had_dock = reg_get_dword("Software\\Emberix\\Taskbar", "Dock", &dock_before);

		/* a bare `reg` is a list, and the line the program is handed is the line typed */
		type_line("reg list");
		CHECK(win_has(sh, "exe: /Apps/reg.exe"));
		CHECK(win_has(sh, "it was given the line: /Apps/reg.exe list"));
		/* Four words and a slash-switch: the shell's three-word split would have cut this to
		 * "reg set Software\\Emberix\\Taskbar", so the whole line surviving is the test. The
		 * window wraps the report at its own width, so the two halves are checked as the two
		 * lines it prints; the words that would have been lost are in the second one. */
		type_line("reg set Software\\Emberix\\Taskbar /v Dock /d 2");
		CHECK(win_wraps(sh, "it was given the line: /Apps/reg.exe set "
				    "Software\\Emberix\\Taskbar /v", "Dock /d 2"));
		/* a value with a space keeps its quotes all the way to the program */
		type_line("reg set Software\\Emberix\\Taskbar /v Name /d \"two words\"");
		CHECK(win_wraps(sh, "it was given the line: /Apps/reg.exe set", "/d \"two words\""));
		/* and the shell did none of it itself: the store is exactly as it was */
		CHECK(reg_count() == values_before);
		unsigned dock_now = 0;
		CHECK(reg_get_dword("Software\\Emberix\\Taskbar", "Dock", &dock_now) == had_dock);
		if (had_dock)
			CHECK(dock_now == dock_before);

		/* the three acts that stay in the shell: init is refused here for the right reason,
		 * and the refusal says the volume was left alone */
		type_line("reg init");
		CHECK(win_has(sh, "reg: no data volume took a mount; nothing was written"));
		/* the store verbs the shell used to do are gone from it, and it says where they are */
		type_line("reg");
		CHECK(win_has(sh, "it was given the line: /Apps/reg.exe list"));
		close_dialogs();
	}

	/* ---------- the text editor types, saves, and reads back ---------- */
	int note = vfs_create(home, "notes.txt");
	CHECK(note > 0);
	struct app *ed = app_open_editor(note);
	CHECK(ed != NULL);
	CHECK(wm_count() == 2);
	for (const char *p = "first line"; *p; p++)
		app_key(ed, *p);
	app_special(ed, GUI_KEY_ENTER);
	CHECK(vfs_size(note) > 0);
	char buf[64] = { 0 };
	memset(buf, 0, sizeof(buf));
	vfs_read(note, 0, buf, sizeof(buf) - 1);
	CHECK(strcmp(buf, "first line") == 0);
	/* the second line, saved by Ctrl+S */
	ed = apps_find_window(ed->win);
	for (const char *p = "second"; *p; p++)
		app_key(ed, *p);
	app_key(ed, 19);
	memset(buf, 0, sizeof(buf));
	vfs_read(note, 0, buf, sizeof(buf) - 1);
	CHECK(strcmp(buf, "first line\nsecond") == 0);
	/* backspace removes one character, and saves */
	app_special(ed, GUI_KEY_BACKSPACE);
	app_key(ed, 19);
	memset(buf, 0, sizeof(buf));
	vfs_read(note, 0, buf, sizeof(buf) - 1);
	CHECK(strcmp(buf, "first line\nsecon") == 0);
	close_window(ed);
	CHECK(apps_count() == 1);

	/* ---------- the file manager browses and opens ---------- */
	struct app *fm = app_open_files(vfs_root());
	CHECK(fm != NULL);
	CHECK(wm_count() == 2);
	struct wm_window *fw = wm_find(fm->win);
	CHECK(fw && strcmp(fw->title, "/") == 0);
	CHECK(win_has(fm->win, "Home"));
	CHECK(win_has(fm->win, "<dir>"));
	/* walk down to Home */
	unsigned home_row = 0, row = 0;
	for (int c = vfs_first_child(vfs_root()); c >= 0; c = vfs_next_sibling(c)) {
		const struct vfs_node *n = vfs_node(c);
		if (!strcmp(n->name, "Home"))
			home_row = row;
		row++;
	}
	for (unsigned i = 0; i < home_row; i++)
		app_special(fm, GUI_KEY_DOWN);
	app_special(fm, GUI_KEY_ENTER);
	fw = wm_find(fm->win);
	CHECK(fw && strcmp(fw->title, "/Home") == 0);
	CHECK(win_has(fm->win, "notes.txt"));
	app_special(fm, GUI_KEY_BACKSPACE);
	fw = wm_find(fm->win);
	CHECK(fw && strcmp(fw->title, "/") == 0);
	close_window(fm);

	/* ---------- the image viewer decodes a real file ---------- */
	struct app *vw = app_open_viewer(vfs_find("/Media/logo.bmp"));
	CHECK(vw != NULL);
	struct wm_window *iw = wm_find(vw->win);
	CHECK(iw && iw->image && iw->image->w > 0 && iw->image->h > 0);
	CHECK(win_has(vw->win, "BMP"));
	close_window(vw);

	/* a file that is not an image raises a dialog, not a crash */
	struct app *bad = app_open_viewer(note);
	CHECK(bad != NULL && bad->kind == APP_DIALOG);
	close_dialogs();

	/* ---------- settings changes the reported version ---------- */
	struct app *st = app_open_settings();
	CHECK(st != NULL);
	CHECK(settings_version_index() == 0);
	app_special(st, GUI_KEY_DOWN);
	CHECK(settings_version_index() == 1);
	app_special(st, GUI_KEY_ENTER);
	CHECK(ntv_current()->build == 22631);
	/* the same window switches the theme */
	CHECK(theme_current_index() == 0);
	app_special(st, GUI_KEY_RIGHT);
	CHECK(theme_current_index() == 1);
	app_special(st, GUI_KEY_LEFT);
	CHECK(theme_current_index() == 0);
	close_window(st);
	(void)ntv_select_name("11");

	/* ---------- opening by path picks the right app ---------- */
	struct app *a1 = app_open_path(note);
	CHECK(a1 && a1->kind == APP_EDITOR);
	close_window(a1);
	struct app *a2 = app_open_path(vfs_find("/Media/ember.png"));
	CHECK(a2 && a2->kind == APP_VIEWER);
	close_window(a2);
	struct app *a3 = app_open_path(vfs_find("/Apps/hello.exe"));
	CHECK(a3 && a3->kind == APP_INFO);
	CHECK(win_has(a3->win, "Running a Windows program is the next layer"));
	close_window(a3);
	struct app *a4 = app_open_path(home);
	CHECK(a4 && a4->kind == APP_FILES);
	close_window(a4);

	/* ---------- the shell lists and closes windows ---------- */
	type_line("win");
	CHECK(win_has(sh, "Hearth Shell"));
	type_line("theme ember");
	CHECK(theme_current_index() == 1);
	CHECK(win_has(sh, "Theme is now Ember"));
	type_line("theme");
	/* every theme by name, so a stale hand-written list cannot pass this */
	for (unsigned ti = 0; ti < theme_count(); ti++)
		CHECK(win_has(sh, theme_at(ti)->name));
	type_line("theme plaid");
	CHECK(win_has(sh, "theme: no such theme"));
	close_dialogs();
	type_line("theme luna");
	CHECK(theme_current_index() == 0);
	type_line("msgbox something went wrong");
	CHECK(apps_count() == 2);
	CHECK(win_has(sh, "something went wrong"));
	close_dialogs();
	type_line("files /System");
	CHECK(win_has(sh, "file manager opened"));
	CHECK(apps_count() == 2);
	/* the app table never holds more than it says */
	unsigned before = apps_count();
	while (apps_count() < APP_MAX && app_dialog("Full", "x"))
		;
	CHECK(apps_count() == APP_MAX);
	CHECK(app_dialog("Too many", "x") == NULL);
	CHECK(apps_count() == APP_MAX);
	while (apps_count() > before) {
		struct app *last = apps_at(apps_count() - 1);
		int id = last->win;
		wm_close(id);
		apps_window_closed(id);
	}
	CHECK(apps_count() == before);

	/* ---------- a compiled Cinder app runs from the tree ---------- */
	{
		int apps_dir = vfs_ensure_dir("/Apps");
		CHECK(apps_dir >= 0);
		int node = vfs_child(apps_dir, "demo.cin");
		if (node < 0) {
			node = vfs_create(apps_dir, "demo.cin");
			CHECK(node >= 0);
			CHECK(vfs_set_contents(node, builtin_cinderdemo, builtin_cinderdemo_size));
		}
		struct app *c = app_open_path(node);
		CHECK(c != NULL && c->kind == APP_CINDER);
		CHECK(c->error == NULL);
		CHECK(c->steps > 100);
		CHECK(win_has(c->win, "square 6 = 36"));
		CHECK(win_has(c->win, "primes below 50: 15"));
		CHECK(win_has(c->win, "the biggest square is 36"));
		unsigned lines = wm_find(c->win)->lines;
		/* Enter runs it again and the output is replaced, not appended */
		CHECK(app_special(c, GUI_KEY_ENTER));
		CHECK(wm_find(c->win)->lines == lines);
		CHECK(win_has(c->win, "primes below 50: 15"));
		int cwin = c->win;
		wm_close(cwin);
		apps_window_closed(cwin);

		/* the second compiled app, the one the image embeds at /Apps/hello.cin */
		int hnode = vfs_child(apps_dir, "hello.cin");
		if (hnode < 0) {
			hnode = vfs_create(apps_dir, "hello.cin");
			CHECK(hnode >= 0);
			CHECK(vfs_set_contents(hnode, builtin_cinderhello, builtin_cinderhello_size));
		}
		struct app *h = app_open_path(hnode);
		CHECK(h != NULL && h->kind == APP_CINDER);
		CHECK(h->error == NULL);
		CHECK(win_has(h->win, "hello, world"));
		CHECK(win_has(h->win, "the bigger of 12 and 7 is 12"));
		int hwin = h->win;
		wm_close(hwin);
		apps_window_closed(hwin);

		/* more output than the window holds: it shows the end, and the arrows walk back */
		int mnode = vfs_child(apps_dir, "many.cin");
		if (mnode < 0) {
			mnode = vfs_create(apps_dir, "many.cin");
			CHECK(mnode >= 0);
			CHECK(vfs_set_contents(mnode, builtin_cindermany, builtin_cindermany_size));
		}
		struct app *m = app_open_path(mnode);
		CHECK(m != NULL && m->kind == APP_CINDER);
		CHECK(m->error == NULL);
		CHECK(win_has(m->win, "the end"));
		CHECK(m->top > 0);
		CHECK(!win_has(m->win, "line 1 of thirty"));
		for (unsigned i = 0; i < 40; i++)
			(void)app_special(m, GUI_KEY_UP);
		CHECK(win_has(m->win, "line 1 of thirty"));
		int mwin = m->win;
		wm_close(mwin);
		apps_window_closed(mwin);

		/* a file that is not a compiled app says why, in its own window */
		static const char junk[] = "CIN1" "\x02" " not a compiled program";
		int bad = vfs_create(apps_dir, "broken.cin");
		CHECK(bad >= 0);
		CHECK(vfs_set_contents(bad, junk, sizeof(junk) - 1));
		struct app *b = app_open_path(bad);
		CHECK(b != NULL && b->kind == APP_CINDER);
		CHECK(b->error != NULL);
		CHECK(win_has(b->win, "stopped: "));
		int bwin = b->win;
		wm_close(bwin);
		apps_window_closed(bwin);

		/* a graphical Cinder app on the Ember API: Lights Out, in a window, from the desktop path.
		 * Painted for real, then driven with keys and a click, and checked on the pixels. */
		int ln = vfs_child(apps_dir, "lights.cin");
		if (ln < 0) {
			ln = vfs_create(apps_dir, "lights.cin");
			CHECK(ln >= 0);
			CHECK(vfs_set_contents(ln, builtin_cinderlights, builtin_cinderlights_size));
		}
		struct app *la = app_open_path(ln);
		CHECK(la != NULL && la->kind == APP_CINDER);
		CHECK(la->error == NULL);
		CHECK(la->graphic);
		static uint32_t lfb[800 * 600];
		struct surface ls;
		surf_init(&ls, lfb, 800, 600, 800);
		wm_render(&ls);
		CHECK(la->error == NULL);
		CHECK(la->ember.slot[0] == 1);              /* the program ran, from a paint */
		CHECK(la->ember.slot[1] == 0);
		int lx = 0, ly = 0, lw = 0, lh = 0;
		wm_content_rect(wm_find(la->win), &lx, &ly, &lw, &lh);
		unsigned amber = 0, base = 0;
		for (int yy = 0; yy < lh; yy++)
			for (int xx = 0; xx < lw; xx++) {
				uint32_t px = lfb[(ly + yy) * 800 + lx + xx] & 0xFFFFFFu;
				if (px == gui_rgb(255, 196, 64))
					amber++;
				if (px == gui_rgb(48, 52, 66))
					base++;
			}
		CHECK(amber > 0 && base > 0);
		CHECK(amber + base == 25 * 36 * 36);          /* every lamp drawn whole, the cursor ring clear of them */
		/* the lamp under the cursor, then a key through the real routing, then a repaint */
		int64_t before[5] = { la->ember.slot[5 + 2 * 5 + 2], la->ember.slot[5 + 2 * 5 + 1],
				      la->ember.slot[5 + 2 * 5 + 3], la->ember.slot[5 + 1 * 5 + 2],
				      la->ember.slot[5 + 3 * 5 + 2] };
		CHECK(app_key(la, ' '));
		wm_render(&ls);
		CHECK(la->ember.slot[1] == 1);              /* one move */
		CHECK(la->ember.slot[5 + 2 * 5 + 2] == 1 - before[0]);
		CHECK(la->ember.slot[5 + 2 * 5 + 1] == 1 - before[1]);
		CHECK(la->ember.slot[5 + 2 * 5 + 3] == 1 - before[2]);
		CHECK(la->ember.slot[5 + 1 * 5 + 2] == 1 - before[3]);
		CHECK(la->ember.slot[5 + 3 * 5 + 2] == 1 - before[4]);
		CHECK(app_special(la, GUI_KEY_LEFT));
		wm_render(&ls);
		CHECK(la->ember.slot[2] == 1 && la->ember.slot[3] == 2);   /* the cursor moved, no move spent */
		CHECK(la->ember.slot[1] == 1);
		/* a click on cell (4, 0): cursor goes there and the cell presses */
		{
			struct wm_window *lw2 = wm_find(la->win);
			CHECK(lw2 && lw2->click);
			lw2->click(lw2->click_ctx, 20 + 4 * 40 + 5, 28 + 5);
		}
		wm_render(&ls);
		CHECK(la->ember.slot[2] == 4 && la->ember.slot[3] == 0);
		CHECK(la->ember.slot[1] == 2);
		int lwin = la->win;
		wm_close(lwin);
		apps_window_closed(lwin);

		/* the rasteriser in a window, opened by the shell's `gl` command, painted and compared */
		{
			unsigned apps_before = apps_count();
			shell_exec("gl pause");
			CHECK(apps_count() == apps_before + 1);
			struct app *ga = NULL;
			for (unsigned i = 0; i < apps_count(); i++)
				if (apps_at(i)->kind == APP_GL)
					ga = apps_at(i);
			CHECK(ga != NULL);
			if (ga) {
				static uint32_t gfb[800 * 600];
				struct surface gs;
				surf_init(&gs, gfb, 800, 600, 800);
				wm_render(&gs);
				CHECK(glapp_last_triangles() == 12);
				int gx = 0, gy = 0, gw = 0, gh = 0;
				wm_content_rect(wm_find(ga->win), &gx, &gy, &gw, &gh);
				/* the cube's face colours are on the window's pixels, and the background too */
				unsigned col[6] = { 0 }, bg = 0;
				static const uint32_t face[6] = { 0xE05555u, 0x55C070u, 0x4070E0u, 0xE0B040u,
								  0xA050D0u, 0x40C0C0u };
				for (int yy = 0; yy < gh; yy++)
					for (int xx = 0; xx < gw; xx++) {
						uint32_t px = gfb[(gy + yy) * 800 + gx + xx] & 0xFFFFFFu;
						if (px == 0x0E1016u)
							bg++;
						for (int f = 0; f < 6; f++)
							if (px == face[f])
								col[f]++;
					}
				unsigned seen = 0, covered = 0;
				for (int f = 0; f < 6; f++) {
					if (col[f])
						seen++;
					covered += col[f];
				}
				CHECK(seen >= 3);              /* a cube shows three or more faces */
				CHECK(covered > 5000);
				CHECK(bg > 20000);
				/* paused: a second paint is pixel-identical; unpaused it turns */
				static uint32_t gfb2[800 * 600];
				struct surface gs2;
				surf_init(&gs2, gfb2, 800, 600, 800);
				wm_render(&gs2);
				for (int yy = 0; yy < gh; yy++)
					CHECK(memcmp(&gfb[(gy + yy) * 800 + gx], &gfb2[(gy + yy) * 800 + gx],
						     (size_t)gw * 4) == 0);   /* paused: the same picture */
				unsigned ang0 = ga->gl_angle;
				wm_render(&gs2);
				CHECK(ga->gl_angle == ang0);
				CHECK(app_key(ga, ' '));        /* resume */
				CHECK(!ga->gl_paused);
				wm_render(&gs2);
				CHECK(ga->gl_angle == (ang0 + 3) % 360);
				unsigned diff = 0;
				for (int yy = 0; yy < gh; yy++)
					for (int xx = 0; xx < gw; xx++)
						if (gfb[(gy + yy) * 800 + gx + xx] != gfb2[(gy + yy) * 800 + gx + xx])
							diff++;
				CHECK(diff > 500);                 /* turning changes the picture */
				CHECK(app_special(ga, GUI_KEY_RIGHT));
				CHECK(ga->gl_paused && ga->gl_angle == (ang0 + 3 + 15) % 360);
				int gwin = ga->win;
				wm_close(gwin);
				apps_window_closed(gwin);
			}
		}

		/* network and sound commands, through the shell: tested halves run, the rest says unsupported */
		{
			int shw = shell_window();
			shell_exec("ping 10.0.2.2");
			CHECK(win_has(shw, "reply after 2 polls (SIMULATED peer"));
			shell_exec("ping 10.0.2.77");
			CHECK(win_has(shw, "no ARP reply"));
			shell_exec("ping nonsense");
			CHECK(win_has(shw, "give an IPv4 address"));
			shell_exec("beep 440");
			CHECK(win_has(shw, "rendered 50 ms of 440 Hz"));
			/* the host has no codec, so the command must say it did not play and why */
			CHECK(win_has(shw, "not played: no audio stream"));
			shell_exec("beep 5");
			CHECK(win_has(shw, "between 20 and 20000"));
			shell_exec("help ping");
			CHECK(win_has(shw, "ping"));
			/* the card and its interrupt switch: a host build has neither, and says so */
			shell_exec("net");
			CHECK(win_has(shw, "no network card: a host build has no card behind the driver"));
			shell_exec("net irq on");
			CHECK(win_has(shw, "net irq: no network card"));
			shell_exec("net irq sideways");
			CHECK(win_has(shw, "net irq: say on or off"));
		}

		/* the Vulkan shape, through the shell: two pipelines, a descriptor set, a fence, pixels */
		{
			int apps_vk_before = (int)apps_count();
			shell_exec("vk pause");
			struct app *va = NULL;
			for (unsigned i = 0; i < apps_count(); i++)
				if (apps_at(i)->kind == APP_VK)
					va = apps_at(i);
			CHECK(va != NULL);
			CHECK((int)apps_count() == apps_vk_before + 1);
			if (va) {
				static uint32_t vfb[800 * 600];
				struct surface vs;
				surf_init(&vs, vfb, 800, 600, 800);
				wm_render(&vs);
				CHECK(vkapp_last_triangles() == 15);
				CHECK(vkapp_last_fence());
				int vx = 0, vy = 0, vw = 0, vh = 0;
				wm_content_rect(wm_find(va->win), &vx, &vy, &vw, &vh);
				static const uint32_t face[6] = { 0xE05555u, 0x55C070u, 0x4070E0u,
								  0xE0B040u, 0xA050D0u, 0x40C0C0u };
				unsigned face_px = 0, vk_bg_px = 0;
				for (int yy = 0; yy < vh; yy++)
					for (int xx = 0; xx < vw; xx++) {
						uint32_t px = vfb[(vy + yy) * 800 + vx + xx] & 0xFFFFFFu;
						for (int f = 0; f < 6; f++)
							if (px == face[f])
								face_px++;
						if (px == 0x0E1016u)
							vk_bg_px++;
					}
				CHECK(face_px > 500);      /* the cube is on the window's pixels */
				CHECK(vk_bg_px > 100);     /* and the frame's clear reached the rest */
			}
		}

		/* the boot self-test: every line is decided by running code, and a broken file fails it */
		{
			/* make sure the programs it reads are where the image puts them */
			int hello = vfs_child(apps_dir, "hello.cin");
			if (hello < 0) {
				hello = vfs_create(apps_dir, "hello.cin");
				CHECK(vfs_set_contents(hello, builtin_cinderhello, builtin_cinderhello_size));
			}
			extern const uint8_t builtin_testnotepad[];
			extern const size_t builtin_testnotepad_size;
			int npx = vfs_child(apps_dir, "notepad.exe");
			if (npx < 0) {
				npx = vfs_create(apps_dir, "notepad.exe");
				CHECK(npx >= 0);
				CHECK(vfs_set_contents(npx, builtin_testnotepad, builtin_testnotepad_size));
			}
			{
				static uint8_t nb[16384];
				size_t nn = vfs_read(npx, 0, nb, vfs_size(npx));
				struct win32_import_check ic;
				CHECK(win32_check_imports(nb, nn, &ic));
				CHECK(ic.declared == 24 && ic.resolved == 24 && ic.unresolved == 0);
				/* the interactive path the kernel uses: the entry returns, the window stays, and
				 * typed characters and clicks reach the window procedure through win32_pump */
				struct win32_result pr;
				win32_pending_keys(NULL, 0);
				win32_pending_clicks(NULL, 0);
				CHECK(win32_run(nb, nn, &pr));
				{
					/* nothing has painted yet: GetClientRect must still answer the rectangle the
					 * window manager laid the window out to, not 0x0 */
					int32_t cr[4] = { -1, -1, -1, -1 };
					CHECK(win32_test_client_rect(cr));
					CHECK(cr[0] == 0 && cr[1] == 0 && cr[2] > 0 && cr[3] > 0);
					int cx = 0, cy = 0, cwid = 0, chei = 0;
					struct wm_window *cw0 = wm_find(win32_test_window_id());
					CHECK(cw0 != NULL);
					wm_content_rect(cw0, &cx, &cy, &cwid, &chei);
					CHECK(cr[2] == cwid);
				}
				static uint32_t px[800 * 600];
				struct surface sc;
				surf_init(&sc, px, 800, 600, 800);
				uint32_t g0 = dbg_glyphs;
				wm_render(&sc);
				uint32_t blank = dbg_glyphs - g0;
				CHECK(win32_type('H') && win32_type('i') && win32_type('!'));
				g0 = dbg_glyphs;
				wm_render(&sc);
				CHECK(dbg_glyphs - g0 == blank + 3);        /* three more letters on the page */
				CHECK(win32_type(0x08));                    /* Backspace */
				g0 = dbg_glyphs;
				wm_render(&sc);
				CHECK(dbg_glyphs - g0 == blank + 2);
				CHECK(wm_owner_window(WIN32_CUP_OWNER) != NULL);
				win32_stop();
				CHECK(wm_owner_window(WIN32_CUP_OWNER) == NULL);
				CHECK(!win32_type('x'));                    /* nothing left to type into */
			}
			struct smoke_report sr;
			smoke_run(&sr);

			CHECK(sr.n == 19);
			CHECK(sr.fail == 0);
			/* network, audio and the three disk lines never pass on a host, and the two
			 * ring 3 lines cannot run either */
			CHECK(sr.pass == 8 && sr.unsupported == 11);
			/* a line that did not run is not counted as a pass: on a host build nothing
			 * is left unrun, and the summary says so in as many words */
			CHECK(sr.notrun == 0);
			CHECK(strstr(sr.summary, "0 not run") != NULL);
			/* every line has to be there, by name, and each skip has to say why */
			static const char *want[19] = { "cinder", "ember", "gl", "vulkan", "personality",
							"pe-load", "pe-run", "gdi", "network", "audio",
							"disk-mount", "disk-list", "disk-read", "console",
							"cell-store", "ring3", "fault", "probes", "kill" };
			for (unsigned i = 0; i < 19; i++)
				CHECK(!strcmp(sr.line[i].name, want[i]));
			for (unsigned i = 0; i < sr.n; i++)
				if (!strcmp(sr.line[i].name, "ring3") ||
				    !strcmp(sr.line[i].name, "fault") ||
				    !strcmp(sr.line[i].name, "probes") ||
				    !strcmp(sr.line[i].name, "kill"))
					CHECK(sr.line[i].state == SMOKE_UNSUPPORTED &&
					      sr.line[i].detail[0] != 0);
			/* the network line names the card, and the card says there is none */
			for (unsigned i = 0; i < sr.n; i++)
				if (!strcmp(sr.line[i].name, "network"))
					CHECK(strstr(sr.line[i].detail, "no card") != NULL);
			/* the Vulkan shape drew a frame here: a pass, not a skip */
			bool vk_pass = false;
			for (unsigned i = 0; i < sr.n; i++)
				if (!strcmp(sr.line[i].name, "vulkan"))
					vk_pass = sr.line[i].state == SMOKE_PASS;
			CHECK(vk_pass);
			/* the ring 3 and fault judgements, every branch, without a ring 3: this is
			 * the strongest host-side proof the two lines can have. What it does not
			 * prove is that a Cup really dies on a page fault; that needs a CPU. */
			{
				char d[88];
				struct smoke_ring3_facts f;
				memset(&f, 0, sizeof(f));
				/* a program that ran and exited cleanly is a pass */
				f.started = f.finished = true;
				f.exit_code = 0;
				f.frames = 7;
				CHECK(smoke_ring3_verdict(&f, false, "/Apps/notepad.exe", d,
							  sizeof(d)) == SMOKE_PASS);
				CHECK(strstr(d, "exited 0 after 7 frames") != NULL);
				/* the same facts for a program that was meant to fault is a failure,
				 * and the detail says what happened instead */
				CHECK(smoke_ring3_verdict(&f, true, "/Apps/fault-low.exe", d,
							  sizeof(d)) == SMOKE_FAIL);
				CHECK(strstr(d, "not a fault") != NULL);
				/* a fault is a pass for the fault line and a failure for the run line */
				f.faulted = true;
				CHECK(smoke_ring3_verdict(&f, true, "/Apps/fault-low.exe", d,
							  sizeof(d)) == SMOKE_PASS);
				CHECK(strstr(d, "the kernel kept running") != NULL);
				CHECK(smoke_ring3_verdict(&f, false, "/Apps/notepad.exe", d,
							  sizeof(d)) == SMOKE_FAIL);
				/* still running: a failure that names the frame count */
				f.finished = f.faulted = false;
				f.frames = 200;
				CHECK(smoke_ring3_verdict(&f, false, "/Apps/notepad.exe", d,
							  sizeof(d)) == SMOKE_FAIL);
				CHECK(strstr(d, "still running after 200 frames") != NULL);
				/* never started: a failure that carries the reason the Cup gave */
				f.started = false;
				strcpy(f.why, "no address space for the Cup");
				CHECK(smoke_ring3_verdict(&f, true, "/Apps/fault-low.exe", d,
							  sizeof(d)) == SMOKE_FAIL);
				CHECK(strstr(d, "no address space for the Cup") != NULL);
				/* a caller with no facts or no buffer is refused, not guessed at */
				CHECK(smoke_ring3_verdict(NULL, false, "/Apps/x.exe", d, sizeof(d)) ==
				      SMOKE_FAIL);
				CHECK(smoke_ring3_verdict(&f, false, "/Apps/x.exe", NULL, 0) ==
				      SMOKE_FAIL);
			}
			CHECK(sr.steps > 10);
			CHECK(sr.lamps == 25);
			CHECK(sr.triangles == 12);
			CHECK(sr.imports == 24 && sr.denied == 0);
			CHECK(sr.paints > 0 && sr.glyphs > 0);         /* the PE drew through GDI */
			CHECK(strstr(sr.summary, "Self-test PASS") != NULL);
			CHECK(smoke_last() != NULL);
			shell_exec("smoke");
			CHECK(win_has(shell_window(), "Self-test PASS"));
			CHECK(win_has(shell_window(), "UNSUPPORTED"));
			/* corrupt the Cinder program: the self-test must say FAIL, not pass quietly */
			static const char junk2[] = "CIN1\x02 not a program";
			size_t keep_n = vfs_size(hello);
			static uint8_t keep[4096];
			CHECK(keep_n > 0 && keep_n <= sizeof(keep) && vfs_read(hello, 0, keep, keep_n) == keep_n);
			CHECK(vfs_set_contents(hello, junk2, sizeof(junk2) - 1));
			smoke_run(&sr);
			CHECK(sr.fail == 1);
			CHECK(strstr(sr.summary, "Self-test FAIL") != NULL);
			CHECK(sr.line[0].state == SMOKE_FAIL);
			CHECK(vfs_set_contents(hello, keep, keep_n));
			smoke_run(&sr);
			CHECK(sr.fail == 0);
		}

		/* and a window that cannot grow says which limit it hit */
		{
			int ax = 0, ay = 0, aw = 0, ah = 0;
			wm_work_area(&ax, &ay, &aw, &ah);
			CHECK(aw > 0 && ah > 0);
			int gw = 0, gh = 0;
			host_log_last[0] = 0;
			CHECK(!win32_test_grow(40, 30, aw + 1, ah, &gw, &gh));
			CHECK(gw == 40 && gh == 30);                 /* the buffer it had, untouched */
			CHECK(strstr(host_log_last, "past the work area") != NULL);
			CHECK(win32_test_grow(40, 30, aw, ah, &gw, &gh));
			/* what the program drew survives the growth, and the new area is white */
			CHECK(win32_test_grow_keeps(40, 30, 120, 90));
			CHECK(gw == aw && gh == ah);
		}

		/* the Start menu is built from the tree: it lists both apps and runs one */
		startmenu_open();
		CHECK(startmenu_active());
		unsigned rows = startmenu_rows();
		CHECK(rows >= 10);
		unsigned demo_row = rows;
		for (unsigned i = 0; i < rows; i++) {
			const char *label = startmenu_row_label(i);
			if (label && !strcmp(label, "demo.cin"))
				demo_row = i;
		}
		CHECK(demo_row < rows);
		CHECK(startmenu_row_app(demo_row) >= 0);
		CHECK(startmenu_run_row(demo_row));
		CHECK(!startmenu_active());          /* running a row closes the menu */
		struct app *from_menu = NULL;
		for (unsigned i = 0; i < apps_count(); i++)
			if (apps_at(i)->kind == APP_CINDER &&
			    apps_at(i)->node == startmenu_row_app(demo_row))
				from_menu = apps_at(i);
		CHECK(from_menu != NULL);
		if (from_menu) {
			CHECK(win_has(from_menu->win, "primes below 50: 15"));
			int id = from_menu->win;
			wm_close(id);
			apps_window_closed(id);
		}
	}

	/* the shell is still there and still answers after all that */
	type_line("echo still alive");
	CHECK(win_has(sh, "still alive"));
	CHECK(wm_count() >= 1);

	/* ---------- a program larger than the old 10 KiB file cap, through the shell's exe ---------- */
	{
		extern const uint8_t builtin_testnotepad[];
		extern const size_t builtin_testnotepad_size;
		int w = shell_window();
		CHECK(w > 0);
		int home = vfs_find("/Home");
		CHECK(home > 0);
		int big = vfs_child(home, "big.exe");
		if (big < 0)
			big = vfs_create(home, "big.exe");
		CHECK(big > 0);
		static uint8_t padded[100 * 1024];
		CHECK(builtin_testnotepad_size < sizeof padded);
		memcpy(padded, builtin_testnotepad, builtin_testnotepad_size);
		memset(padded + builtin_testnotepad_size, 0, sizeof padded - builtin_testnotepad_size);
		CHECK(vfs_set_contents(big, padded, sizeof padded));
		CHECK(vfs_size(big) == sizeof padded);
		/* and the bytes really came back: the tail of the padding is still what was written */
		{
			uint8_t tail[16];
			CHECK(vfs_read(big, sizeof padded - sizeof tail, tail, sizeof tail) ==
			      sizeof tail);
			for (size_t k = 0; k < sizeof tail; k++)
				CHECK(tail[k] == 0);
		}
		type_line("exe /Home/big.exe");
		/* the refusal the old buffer gave did not name the file; a load does, so the path
		 * in the window is what separates "read it" from "refused it" */
		CHECK(win_has(w, "/Home/big.exe"));
	}
	/* ---------- the start menu belongs to the shell, not to the window list ---------- */
	{
		type_line("ver");
		CHECK(!wm_overlay_open());
		unsigned before = wm_count();
		int focused_before = wm_focused() ? wm_focused()->id : 0;
		CHECK(focused_before > 0);
		startmenu_open();
		CHECK(wm_overlay_open());
		CHECK(wm_count() == before + 1);
		/* it did not take the keyboard from the window the user was typing in */
		CHECK(wm_focused() && wm_focused()->id == focused_before);
		startmenu_close();
		CHECK(!wm_overlay_open());
		CHECK(wm_count() == before);
		CHECK(wm_focused() && wm_focused()->id == focused_before);
	}
	TEST_DONE();
}
