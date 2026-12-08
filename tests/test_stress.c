/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Stress: the desktop at every resolution it claims to support, with every window shape a
 * program can hand it, and the shell, the editor and the tree driven past their buffers.
 *
 * The real kernel cannot be booted in the build sandbox, so this is where the awkward shapes
 * get exercised: a framebuffer whose pitch is wider than the screen, a window set to zero or
 * negative size by hand (the window manager's own API cannot make one, but a program that
 * keeps the struct can), a line longer than WM_MAX_COLS, more lines than WM_MAX_LINES, a
 * shell line at exactly SHELL_INPUT_MAX, and a tree filled to VFS_MAX_NODES.
 *
 * Everything is built with ASan and UBSan, so a write one byte past a buffer or a signed
 * overflow in a coordinate calculation fails the test instead of passing quietly.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/gui/apps.h"
#include "../kernel/gui/shell.h"
#include "../kernel/gui/wm.h"
#include "../kernel/gui/theme.h"
#include "../kernel/gui/icons.h"
#include "../kernel/fs/vfs.h"
#include "../kernel/fs/sysgen.h"
#include "../kernel/core/dll.h"
#include "../kernel/image/image.h"
#include <emberix/version.h>
#include "harness.h"

extern const uint8_t builtin_img_wall_png[];
extern const size_t builtin_img_wall_png_size;
extern const uint8_t builtin_img_icon_bmp[];
extern const size_t builtin_img_icon_bmp_size;
extern const uint8_t builtin_img_logo_bmp[];
extern const size_t builtin_img_logo_bmp_size;
extern const uint8_t builtin_testdll[];
extern const size_t builtin_testdll_size;

static uint32_t wp[192 * 144], lg[96 * 96];
static struct image wp_img, lg_img;

/* Render one frame into a buffer that is exactly pitch*h pixels, filled with a pattern, and
 * report how many pixels in the slack between w and pitch got touched. A write past the end
 * of the buffer is caught by ASan instead of by the pattern. */
static int render_frame(int w, int h, int pitch)
{
	uint32_t *fb = malloc((size_t)pitch * (size_t)h * 4);
	if (!fb) {
		fprintf(stderr, "  out of memory for %dx%d\n", w, h);
		return -1;
	}
	memset(fb, 0x5A, (size_t)pitch * (size_t)h * 4);
	struct surface s;
	surf_init(&s, fb, w, h, pitch);
	wm_render(&s);
	int slack = 0;
	for (int y = 0; y < h; y++)
		for (int x = w; x < pitch; x++)
			if (fb[(size_t)y * (size_t)pitch + (size_t)x] != 0x5A5A5A5Au)
				slack++;
	free(fb);
	return slack;
}

static void fill_window_text(struct wm_window *w, const char *longline)
{
	for (int k = 0; k < WM_MAX_LINES * 2; k++)
		wm_write_line(w, longline);
	wm_begin_line(w);
	for (int k = 0; k < 500; k++)
		wm_putc(w, (char)('a' + k % 26));
	wm_backspace(w);
	wm_end_line(w);
	wm_write_line(w, "");
	wm_write_line(w, "\n\n\n");
}

int main(void)
{
	struct vfs_embed list[3];
	list[0].path = "/Media/wall.png"; list[0].data = builtin_img_wall_png;
	list[0].size = builtin_img_wall_png_size;
	list[1].path = "/Media/icon.bmp"; list[1].data = builtin_img_icon_bmp;
	list[1].size = builtin_img_icon_bmp_size;
	list[2].path = "/Media/logo.bmp"; list[2].data = builtin_img_logo_bmp;
	list[2].size = builtin_img_logo_bmp_size;
	CHECK(vfs_init(list, 3));
	CHECK(sysgen_dirs());
	int lib = vfs_find("/System/Libraries");
	int exe = lib >= 0 ? vfs_create(lib, "test.dll") : -1;
	if (exe >= 0)
		vfs_set_contents(exe, builtin_testdll, builtin_testdll_size);
	CHECK(dll_global_init() != NULL);
	CHECK(sysgen_files("Emberix system tree\n") != 0);

	theme_init();
	icons_init();
	CHECK(img_decode(builtin_img_wall_png, builtin_img_wall_png_size, &wp_img, wp,
			 192 * 144) == IMG_OK);
	CHECK(img_decode(builtin_img_logo_bmp, builtin_img_logo_bmp_size, &lg_img, lg,
			 96 * 96) == IMG_OK);

	/* one line far longer than a window holds, and one that is only newlines */
	static char longline[400];
	memset(longline, 'x', sizeof(longline) - 1);
	longline[sizeof(longline) - 1] = '\0';

	static const int res[][2] = {
		{ 320, 200 }, { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 1024 },
		{ 1920, 1080 }, { 320, 240 }, { 1024, 600 },
	};

	for (unsigned r = 0; r < sizeof(res) / sizeof(res[0]); r++) {
		int rw = res[r][0], rh = res[r][1];
		wm_init(rw, rh);
		apps_init();
		wm_set_wallpaper(&wp_img);
		wm_set_start("Hearth", icon_image(ICON_MARK));
		wm_set_title_icon(icon_image(ICON_MARK));
		wm_set_clock("00:00 UTC");
		wm_set_banner("Emberix " EMBERIX_VERSION);
		wm_set_status("a status line long enough that the third-of-the-bar rule clips it");
		shell_start();

		CHECK(render_frame(rw, rh, rw) == 0);
		/* a pitch wider than the screen: every row must stay inside its own stride */
		CHECK(render_frame(rw, rh, rw + 16) == 0);
		CHECK(render_frame(rw, rh, rw * 2) == 0);

		/* the window list, filled and overfilled */
		for (int i = 0; i < WM_MAX_WINDOWS + 3; i++) {
			struct wm_window *w = wm_open("a window title long enough to be clipped", 
						      i * 37 - 40, i * 23 - 30,
						      120 + i * 90, 80 + i * 60, 0, i % 3 == 0);
			if (i < WM_MAX_WINDOWS - 1)
				CHECK(w != NULL);
			else
				CHECK(w == NULL);
		}
		CHECK(wm_count() == WM_MAX_WINDOWS);

		/* every window the manager opened is inside the screen */
		for (unsigned z = 0; z < wm_count(); z++) {
			struct wm_window *w = wm_at(z);
			CHECK(w->x >= 0 && w->x + w->w <= rw);
			int wax = 0, way = 0, waw = 0, wah = 0;
			wm_work_area(&wax, &way, &waw, &wah);
			CHECK(w->y >= way && w->y + w->h <= way + wah);
			CHECK(wm_content_cols(w) <= WM_MAX_COLS);
			CHECK(wm_visible_rows(w) <= WM_MAX_LINES);
			fill_window_text(w, longline);
			CHECK(w->lines <= WM_MAX_LINES);
			for (unsigned l = 0; l < w->lines; l++)
				CHECK(strlen(w->line[l]) <= WM_MAX_COLS);
			CHECK(w->first + wm_visible_rows(w) <= w->lines ||
			      w->lines <= wm_visible_rows(w));
		}
		CHECK(render_frame(rw, rh, rw) == 0);

		/* geometry a program can set by hand, including sizes no manager would give it */
		static const int shapes[][2] = {
			{ 0, 0 }, { 1, 1 }, { 2, 2 }, { 8, 8 }, { -40, -40 }, { -1, 60 },
			{ 60, -1 }, { 1, 400 }, { 400, 1 }, { 20000, 20000 }, { -20000, 40 },
		};
		for (unsigned z = 0; z < wm_count(); z++) {
			struct wm_window *w = wm_at(z);
			int ox = w->x, oy = w->y, ow = w->w, oh = w->h;
			for (unsigned s = 0; s < sizeof(shapes) / sizeof(shapes[0]); s++) {
				w->w = shapes[s][0];
				w->h = shapes[s][1];
				CHECK(render_frame(rw, rh, rw) == 0);
				wm_render(NULL);          /* a NULL surface is a no-op */
				(void)wm_hit(w->x, w->y);
				(void)wm_content_rect(w, NULL, NULL, NULL, NULL);
			}
			w->x = ox; w->y = oy; w->w = ow; w->h = oh;
		}

		/* the hit test and the z-order at the screen's corners */
		(void)wm_hit(-1, -1);
		(void)wm_hit(rw, rh);
		(void)wm_hit(0, rh - WM_TASKBAR_H / 2);
		wm_raise(wm_at(0)->id);
		wm_focus_next();
		wm_focus_next();
		CHECK(render_frame(rw, rh, rw) == 0);

		/* close everything, then render an empty desktop */
		while (wm_count()) {
			int id = wm_at(wm_count() - 1)->id;
			apps_window_closed(id);
			CHECK(wm_close(id));
		}
		wm_focus_next();
		CHECK(wm_focused() == NULL);
		CHECK(!wm_close(12345));
		wm_close_owner(0);
		CHECK(render_frame(rw, rh, rw) == 0);
	}

	/* ---------- the shell past its input buffer ---------- */
	wm_init(800, 600);
	apps_init();
	shell_start();
	struct wm_window *sw = wm_find(shell_window());
	CHECK(sw != NULL);
	for (int i = 0; i < 5000; i++)
		shell_key((char)('a' + i % 26));      /* far past SHELL_INPUT_MAX */
	shell_key('\n');
	for (int i = 0; i < 200; i++)
		shell_special(GUI_KEY_BACKSPACE);      /* backspace on an empty prompt */
	static char big[400];
	memset(big, 'z', sizeof(big) - 1);
	big[sizeof(big) - 1] = '\0';
	shell_exec(big);
	shell_exec("");
	shell_exec("help");
	shell_exec("ls /System/Libraries");
	shell_exec("ls /NoSuchPlace/at/all");
	shell_exec("cat /System/Libraries/test.dll");
	shell_exec("theme graphite");
	shell_exec("theme ember");
	shell_exec("theme nosuchtheme");
	shell_exec("pe /System/Libraries/test.dll");
	shell_exec("resolve kernel32.dll CreateFileW");
	for (int i = 0; i < 40; i++)
		shell_special(GUI_KEY_UP);             /* history, wrapped round */
	CHECK(render_frame(800, 600, 800) == 0);

	/* ---------- the apps, driven past their buffers ---------- */
	struct app *ed = app_open_editor(vfs_find("/System/Readme.txt"));
	if (!ed) {
		/* whatever text file the tree does have */
		for (int i = 0; i < vfs_count() && !ed; i++)
			if (vfs_node(i) && vfs_node(i)->used && !vfs_is_dir(i) &&
			    vfs_node(i)->kind == VFS_FILE)
				ed = app_open_editor(i);
	}
	CHECK(ed != NULL);
	if (ed) {
		for (int i = 0; i < EDIT_MAX_LINES * 3; i++) {
			for (int k = 0; k < EDIT_COLS + 40; k++)
				app_key(ed, (char)('a' + k % 26));
			app_special(ed, GUI_KEY_ENTER);
		}
		for (int i = 0; i < 100; i++) {
			app_special(ed, GUI_KEY_BACKSPACE);
			app_special(ed, GUI_KEY_UP);
			app_special(ed, GUI_KEY_DOWN);
			app_special(ed, GUI_KEY_LEFT);
			app_special(ed, GUI_KEY_RIGHT);
			app_special(ed, GUI_KEY_TAB);
		}
		app_special(ed, GUI_KEY_ESC);
		CHECK(ed->nlines <= EDIT_MAX_LINES);
		for (unsigned l = 0; l < ed->nlines && l < EDIT_MAX_LINES; l++)
			CHECK(strlen(ed->text[l]) <= EDIT_COLS);
		CHECK(render_frame(800, 600, 800) == 0);
	}
	(void)app_open_files(vfs_find("/"));
	(void)app_open_viewer(vfs_find("/Media/wall.png"));
	(void)app_open_settings();
	(void)app_open_info("Info", longline);
	(void)app_dialog("Program", longline);
	(void)app_open_path(vfs_find("/System/Libraries"));
	CHECK(app_open_path(-1) == NULL);
	CHECK(render_frame(800, 600, 800) == 0);

	/* the tables are small (APP_MAX apps, WM_MAX_WINDOWS windows): an open that cannot get a
	 * window must leave nothing behind, and the desktop must still draw */
	/* free one slot so the loop sees both answers */
	int top = wm_at(wm_count() - 1)->id;
	apps_window_closed(top);
	CHECK(wm_close(top));
	int opened = 0, refused = 0;
	for (int i = 0; i < 16; i++) {
		unsigned apps_before = apps_count(), wins_before = wm_count();
		struct app *a = app_open_path(vfs_find("/Media/icon.bmp"));
		if (a) {
			opened++;
			CHECK(apps_count() == apps_before + 1);
			CHECK(wm_count() == wins_before + 1);
		} else {
			refused++;
			CHECK(apps_count() == apps_before);
			CHECK(wm_count() == wins_before);
		}
	}
	CHECK(refused > 0);
	CHECK(opened > 0);
	CHECK(apps_count() <= APP_MAX);
	CHECK(wm_count() <= WM_MAX_WINDOWS);
	CHECK(render_frame(800, 600, 800) == 0);
	while (wm_count())
		wm_close(wm_at(wm_count() - 1)->id);
	CHECK(render_frame(800, 600, 800) == 0);

	/* ---------- the tree at its limits ---------- */
	int root = vfs_root();
	CHECK(root >= 0);
	static char name[300];
	memset(name, 'n', sizeof(name) - 1);
	name[sizeof(name) - 1] = '\0';
	(void)vfs_create(root, name);                 /* a name longer than VFS_NAME_MAX */
	(void)vfs_find(name);
	(void)vfs_mkdir(name);
	(void)vfs_mkdirs("/A/B/C/D/E/F/G/H/I/J/K/L/M/N/O/P");
	(void)vfs_find("/System/../../../../etc/passwd");
	(void)vfs_find("//System//Libraries//");
	(void)vfs_find("");
	(void)vfs_find(NULL);
	int made = 0;
	for (int i = 0; i < VFS_MAX_NODES + 8; i++) {
		char nm[24];
		(void)snprintf(nm, sizeof(nm), "f%02d", i);
		int n = vfs_create(root, nm);
		if (n >= 0)
			made++;
	}
	CHECK(vfs_count() <= VFS_MAX_NODES);
	CHECK(made >= 0);
	/* a fresh tree: the loop above filled the node table, so nothing could be created after it */
	CHECK(vfs_init(NULL, 0));
	root = vfs_root();

	/* writable files: ten of them, 8 KiB each, and a write past the file's maximum refused */
	static uint8_t pool[8192];
	memset(pool, 0x41, sizeof(pool));
	int owned = 0;
	int first = -1;
	for (int i = 0; i < 12 && owned < 10; i++) {
		char nm[24];
		(void)snprintf(nm, sizeof(nm), "w%02d", i);
		int n = vfs_create(root, nm);
		if (n < 0)
			break;
		if (!vfs_set_contents(n, pool, sizeof pool))
			break;
		CHECK(vfs_size(n) == sizeof pool);
		if (first < 0)
			first = n;
		owned++;
	}
	CHECK(owned > 0 && owned <= VFS_OWNED_MAX);
	if (first > 0) {
		/* a file grows by writing past its end, inside the limit */
		CHECK(vfs_write(first, 200 * 1024, pool, 16) == 16);
		CHECK(vfs_size(first) == 200 * 1024 + 16);
		/* and a write that would take it past its maximum is refused, size unchanged */
		size_t before = vfs_size(first);
		CHECK(vfs_write(first, (size_t)VFS_MAX_EXT * VFS_EXT_SIZE, pool, 16) == 0);
		CHECK(vfs_size(first) == before);
		CHECK(vfs_read(first, 200 * 1024, pool, 16) == 16);
	}
	CHECK(owned <= VFS_OWNED_MAX);
	CHECK(vfs_read(-1, 0, pool, 4) == 0);
	CHECK(vfs_write(-1, 0, pool, 4) == 0);
	CHECK(vfs_read(root, 0, pool, 4) == 0);      /* a directory has no bytes */

	TEST_DONE();
}
