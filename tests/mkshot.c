/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A screenshot of the desktop, drawn on the host.
 *
 * The same functions the kernel calls: the real window manager, the real apps, the real image
 * decoders, on a buffer instead of the framebuffer. It is how the desktop's look is checked
 * before there is a machine to boot it on, and how a picture of it gets into the report.
 *
 * usage: mkshot <theme> <out.ppm>
 */
#include "../kernel/gui/smoke.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/gui/apps.h"
#include "../kernel/gui/shell.h"
#include "../kernel/gui/wm.h"
#include "../kernel/gui/theme.h"
#include "../kernel/gui/icons.h"
#include "../kernel/gui/startmenu.h"
#include "../kernel/gpu/gl.h"
#include "../kernel/gpu/glapi.h"
#include <emberix/version.h>
#include "../kernel/fs/vfs.h"
#include "../kernel/fs/sysgen.h"
#include "../kernel/core/dll.h"
#include "../kernel/core/win32.h"
#include "../kernel/image/image.h"

extern const uint8_t builtin_img_wall_png[];
extern const size_t builtin_img_wall_png_size;
extern const uint8_t builtin_img_icon_bmp[];
extern const size_t builtin_img_icon_bmp_size;
extern const uint8_t builtin_img_logo_bmp[];
extern const size_t builtin_img_logo_bmp_size;
extern const uint8_t builtin_testnotepad[];
extern const size_t builtin_testnotepad_size;
extern const uint8_t builtin_testloop[];
extern const size_t builtin_testloop_size;
extern const uint8_t builtin_testglcube[];
extern const size_t builtin_testglcube_size;
extern const uint8_t builtin_testdll[];
extern const uint8_t builtin_testexe[];
extern const size_t builtin_testexe_size;
extern const size_t builtin_testdll_size;

static int W = 800;
static int H = 600;

static uint32_t wp[400 * 300], lg[96 * 96];
static struct image wp_img, lg_img;

static void type(const char *s)
{
	for (const char *p = s; *p; p++)
		shell_key(*p);
	shell_special(GUI_KEY_ENTER);
}

static void quad3(struct gl_ctx *g, const int32_t v[12], uint32_t c)
{
	gl_color(g, (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c);
	gl_begin(g, GL_QUADS);
	for (int i = 0; i < 4; i++)
		gl_vertex(g, v[i * 3], v[i * 3 + 1], v[i * 3 + 2]);
	gl_end(g);
}

/* Six faces of a cube of half-size q, centred on the origin, each its own colour. */
static void mkshot_cube(struct gl_ctx *g, int32_t q)
{
	static const uint32_t f[6] = { 0x00E05555u, 0x0055C070u, 0x004070E0u,
				      0x00E0B040u, 0x00A050D0u, 0x0040C0C0u };
	const int32_t front[12] = { -q, -q, q, q, -q, q, q, q, q, -q, q, q };
	const int32_t back[12] = { -q, -q, -q, -q, q, -q, q, q, -q, q, -q, -q };
	const int32_t left[12] = { -q, -q, -q, -q, -q, q, -q, q, q, -q, q, -q };
	const int32_t right[12] = { q, -q, q, q, -q, -q, q, q, -q, q, q, q };
	const int32_t top[12] = { -q, q, q, q, q, q, q, q, -q, -q, q, -q };
	const int32_t bottom[12] = { -q, -q, -q, q, -q, -q, q, -q, q, -q, -q, q };
	quad3(g, front, f[0]);
	quad3(g, back, f[1]);
	quad3(g, left, f[2]);
	quad3(g, right, f[3]);
	quad3(g, top, f[4]);
	quad3(g, bottom, f[5]);
}


int main(int argc, char **argv)
{
	const char *theme = argc > 1 ? argv[1] : "ember";
	const char *out = argc > 2 ? argv[2] : "/tmp/shot.ppm";
	const char *scene = argc > 3 ? argv[3] : "desktop";
	bool games = !strcmp(scene, "games");
	bool run_exe = !strcmp(scene, "exe");
	bool start_menu = !strcmp(scene, "start");
	/* the same menu with the pointer resting on a row, so the hover state is on screen */
	bool hover_scene = !strcmp(scene, "starthover");
	if (hover_scene)
		start_menu = true;
	bool mines = !strcmp(scene, "mines");
	bool desk_scene = !strcmp(scene, "desk");
	bool files_scene = !strcmp(scene, "files");
	bool scroll = !strcmp(scene, "scroll");
	bool glass_scene = !strcmp(scene, "glass");
	bool cinder_scene = !strcmp(scene, "cinder");
	bool loop_scene = !strcmp(scene, "loop");
	bool note_scene = !strcmp(scene, "notepad");
	bool shell_scene = !strcmp(scene, "shell");
	bool wget_scene = !strcmp(scene, "wget");
	bool brand_scene = !strcmp(scene, "brand");
	if (brand_scene)
		start_menu = true;
	bool gl_scene = !strcmp(scene, "gl");
	bool ember_scene = !strcmp(scene, "ember");
	bool glwin_scene = !strcmp(scene, "glwin");
	bool vk_scene = !strcmp(scene, "vk");
	bool smoke_scene = !strcmp(scene, "smoke");
	bool ring3_scene = !strcmp(scene, "ring3");
	bool glcube_scene = !strcmp(scene, "glcube");
	bool aero_scene = !strcmp(scene, "aero");
	bool panel_scene = !strcmp(scene, "panel");
	bool barmenu_scene = !strcmp(scene, "barmenu");
	if (smoke_scene || glwin_scene || vk_scene || ember_scene || games || cinder_scene || loop_scene || note_scene || shell_scene || wget_scene || brand_scene || gl_scene || ring3_scene || glcube_scene || aero_scene || panel_scene || barmenu_scene || start_menu || desk_scene || files_scene || mines) {
		W = 1024;
		H = 768;
	}

	extern const uint8_t builtin_img_wall_luna_png[], builtin_img_wall_ember_png[];
	extern const uint8_t builtin_img_wall_graphite_png[];
	extern const size_t builtin_img_wall_luna_png_size, builtin_img_wall_ember_png_size;
	extern const size_t builtin_img_wall_graphite_png_size;
	struct vfs_embed list[3];
	list[0].path = "/Media/wall.png"; list[0].data = builtin_img_wall_png;
	list[0].size = builtin_img_wall_png_size;
	list[1].path = "/Media/icon.bmp"; list[1].data = builtin_img_icon_bmp;
	list[1].size = builtin_img_icon_bmp_size;
	list[2].path = "/Media/logo.bmp"; list[2].data = builtin_img_logo_bmp;
	list[2].size = builtin_img_logo_bmp_size;
	if (!vfs_init(list, 3)) {
		fprintf(stderr, "tree failed\n");
		return 1;
	}
	if (!sysgen_dirs()) {
		fprintf(stderr, "folders failed\n");
		return 1;
	}
	/* the compiled Cinder apps, at the paths the image puts them */
	extern const uint8_t builtin_cinderdemo[], builtin_cinderhello[], builtin_cindermany[];
	extern const size_t builtin_cinderdemo_size, builtin_cinderhello_size, builtin_cindermany_size;
	if (smoke_scene) {
		extern const uint8_t builtin_cinderlights[], builtin_cinderhello[], builtin_testnotepad[];
		extern const size_t builtin_cinderlights_size, builtin_cinderhello_size, builtin_testnotepad_size;
		int adir = vfs_ensure_dir("/Apps");
		int l = vfs_create(adir, "lights.cin");
		if (l >= 0)
			vfs_set_contents(l, builtin_cinderlights, builtin_cinderlights_size);
		int h2 = vfs_create(adir, "hello.cin");
		if (h2 >= 0)
			vfs_set_contents(h2, builtin_cinderhello, builtin_cinderhello_size);
		int np = vfs_create(adir, "notepad.exe");
		if (np >= 0)
			vfs_set_contents(np, builtin_testnotepad, builtin_testnotepad_size);
	}
	if (ember_scene) {
		extern const uint8_t builtin_cinderlights[], builtin_cinderpad[];
		extern const size_t builtin_cinderlights_size, builtin_cinderpad_size;
		int adir = vfs_ensure_dir("/Apps");
		int l = vfs_create(adir, "lights.cin");
		if (l >= 0)
			vfs_set_contents(l, builtin_cinderlights, builtin_cinderlights_size);
		int pd = vfs_create(adir, "pad.cin");
		if (pd >= 0)
			vfs_set_contents(pd, builtin_cinderpad, builtin_cinderpad_size);
	}
	if (cinder_scene || start_menu) {
		int adir = vfs_ensure_dir("/Apps");
		int d = vfs_create(adir, "demo.cin");
		if (d >= 0)
			vfs_set_contents(d, builtin_cinderdemo, builtin_cinderdemo_size);
		int h = vfs_create(adir, "hello.cin");
		if (h >= 0)
			vfs_set_contents(h, builtin_cinderhello, builtin_cinderhello_size);
		int mny = vfs_create(adir, "many.cin");
		if (mny >= 0)
			vfs_set_contents(mny, builtin_cindermany, builtin_cindermany_size);
	}
	int exe = vfs_create(vfs_find("/System/Libraries"), "test.dll");
	if (exe >= 0)
		vfs_set_contents(exe, builtin_testdll, builtin_testdll_size);
	if (dll_global_init() == NULL) {
		fprintf(stderr, "registry failed\n");
		return 1;
	}
	/* the same files the kernel writes at boot */
	if (sysgen_files("Emberix system tree\n") == 0) {
		fprintf(stderr, "no generated files\n");
		return 1;
	}

	theme_init();
	if (!theme_select_name(theme))
		theme_select(0);
	wm_init(W, H);
	apps_init();
	icons_init();

	/* the theme's photograph, the same file the kernel has at /Media/wall-<theme>.png */
	const uint8_t *wall = builtin_img_wall_luna_png;
	size_t wall_size = builtin_img_wall_luna_png_size;
	if (theme_current_index() == 1) {
		wall = builtin_img_wall_ember_png;
		wall_size = builtin_img_wall_ember_png_size;
	} else if (theme_current_index() == 2) {
		wall = builtin_img_wall_graphite_png;
		wall_size = builtin_img_wall_graphite_png_size;
	}
	if (img_decode(wall, wall_size, &wp_img, wp, 400 * 300) == IMG_OK)
		wm_set_wallpaper(&wp_img);
	bool logo = img_decode(builtin_img_logo_bmp, builtin_img_logo_bmp_size, &lg_img, lg,
			       96 * 96) == IMG_OK;
	wm_set_start("Hearth", icon_image(ICON_MARK));
	wm_set_title_icon(icon_image(ICON_MARK));
	/* the kernel does not put logo.bmp on the wallpaper (it is the decoder's test picture) */
	(void)logo;
	wm_set_clock("01:20 UTC");
	wm_set_banner("Emberix " EMBERIX_VERSION);
	/* the desktop turns glass on, so every scene renders what the machine draws; the
	 * "noglass" scene is the classic frame, still the fallback when there is no wallpaper */
	(void)glass_scene;
	wm_set_glass(strcmp(scene, "noglass") != 0);

	shell_start();
	if (games) {
		/* the three games, mid-play, in the windows they open themselves */
		struct app *m = app_open_game(GAME_MINES);
		if (m) {
			game_key(&m->game, 'd');
			game_key(&m->game, 'd');
			game_key(&m->game, 's');
			game_key(&m->game, ' ');
			game_key(&m->game, 'd');
			game_key(&m->game, 'd');
			game_key(&m->game, 'f');
			app_redraw(m);
			struct wm_window *w = wm_find(m->win);
			if (w) { w->x = 8; w->y = WM_TOP_BAR + 6; }
		}
		struct app *sn = app_open_game(GAME_SNAKE);
		if (sn) {
			for (int i = 0; i < 6; i++)
				game_key(&sn->game, i < 4 ? 'd' : 's');
			app_redraw(sn);
			struct wm_window *w = wm_find(sn->win);
			if (w) { w->x = 286; w->y = WM_TOP_BAR + 6; }
		}
		struct app *li = app_open_game(GAME_LIGHTS);
		if (li) {
			game_key(&li->game, 'd');
			game_key(&li->game, ' ');
			game_key(&li->game, 'd');
			game_key(&li->game, 's');
			game_key(&li->game, ' ');
			app_redraw(li);
			struct wm_window *w = wm_find(li->win);
			if (w) { w->x = 670; w->y = WM_TOP_BAR + 6; }
		}
		wm_set_status("Games: Minesweeper, Snake, Lights Out (mines / snake / lights)");
		wm_set_clock("01:20 UTC");
	}
	if (run_exe) {
		/* the test .exe, run through the Win32 personality: its own code, its own strings */
		struct win32_result r;
		win32_run(builtin_testexe, builtin_testexe_size, &r);
		/* the two windows the program asked for, side by side */
		for (unsigned z = 0; z < wm_count(); z++) {
			struct wm_window *w = wm_at(z);
			if (!strcmp(w->title, "Emberix Test")) {
				w->x = 372;
				w->y = WM_TOP_BAR + 30;
			} else if (!strcmp(w->title, "test.exe")) {
				w->x = 24;
				w->y = WM_TOP_BAR + 250;
			}
		}
		wm_set_status("test.exe: user32!MessageBoxW and user32!CreateWindowExW, from its own code");
		wm_set_clock("01:20 UTC");
	}
	if (scroll) {
		/* the shell with more text than fits, scrolled up a little, so the bar and its thumb
		 * are where a person would see them after reading back through the list */
		type("help");
		struct wm_window *w = wm_find(shell_window());
		if (w) {
			w->x = 6;
			w->y = 6;
			w->w = 612;
			w->h = 470;
			wm_scroll(w, -14);
		}
	} else if (mines) {
		/* Minesweeper after two real clicks: the same path a person's mouse takes -
		 * wm_mouse_buttons -> the window's click hook -> the board - so the picture shows
		 * cells that were uncovered by clicking, not a board drawn by hand. */
		wm_close(shell_window());   /* the game alone, not a game behind a shell */
		struct app *g = app_open_game(GAME_MINES);
		if (g && wm_find(g->win)) {
			struct wm_window *w = wm_find(g->win);
			w->x = 260;
			w->y = 40;
			w->w = 560;
			w->h = 600;
			app_redraw(g);      /* the board is drawn to the window it is in, so redraw after a resize */
			int cx0 = 0, cy0 = 0, cw = 0, ch = 0;
			wm_content_rect(w, &cx0, &cy0, &cw, &ch);
			int top = WM_LINE_H + 2;
			if (ch - top < 8)
				top = 0;
			int bh = ch - top;
			int cell = (cw < bh ? cw : bh) / MINE_W;
			if (cell > 34)
				cell = 34;
			if (cell < 6)
				cell = 6;
			int ox = cx0 + (cw - cell * MINE_W) / 2;
			int oy = cy0 + top + (bh - cell * MINE_H) / 2;
			int cells[2][2] = { { 4, 4 }, { 6, 6 } };
			for (unsigned i = 0; i < 2; i++) {
				int px = ox + cells[i][0] * cell + cell / 2;
				int py = oy + cells[i][1] * cell + cell / 2;
				wm_mouse_move(px, py);
				wm_mouse_buttons(px, py, true, false);
				wm_mouse_buttons(px, py, false, false);
			}
		}
	} else if (smoke_scene) {
		smoke_boot();
	} else if (glwin_scene) {
		type("gl pause");
		struct wm_window *sh = wm_find(shell_window());
		if (sh) {
			sh->x = 6; sh->y = 6; sh->w = 420; sh->h = 200;
		}
		for (unsigned i = 0; i < apps_count(); i++)
			if (apps_at(i)->kind == APP_GL) {
				struct wm_window *w = wm_find(apps_at(i)->win);
				apps_at(i)->gl_angle = 38;
				w->x = 440; w->y = 6; w->w = 380; w->h = 400;
			}
	} else if (vk_scene) {
		type("vk pause");
		struct wm_window *sh = wm_find(shell_window());
		if (sh) {
			sh->x = 6; sh->y = 6; sh->w = 420; sh->h = 200;
		}
		for (unsigned i = 0; i < apps_count(); i++)
			if (apps_at(i)->kind == APP_VK) {
				struct wm_window *w = wm_find(apps_at(i)->win);
				apps_at(i)->vk_angle = 38;
				w->x = 440; w->y = 6; w->w = 380; w->h = 400;
			}
	} else if (ember_scene) {
		/* two graphical Cinder programs on the Ember API, driven with real key events */
		struct app *la = app_open_cinder(vfs_find("/Apps/lights.cin"));
		struct app *pa = app_open_cinder(vfs_find("/Apps/pad.cin"));
		if (la && wm_find(la->win)) {
			struct wm_window *w = wm_find(la->win);
			w->x = 20; w->y = 20; w->w = 260; w->h = 290;
		}
		if (pa && wm_find(pa->win)) {
			struct wm_window *w = wm_find(pa->win);
			w->x = 300; w->y = 20; w->w = 330; w->h = 250;
		}
		/* paint once so each program initialises, then play */
		struct surface screen;
		uint32_t *sfb = malloc((size_t)W * H * 4);
		surf_init(&screen, sfb, W, H, W);
		wm_render(&screen);
		if (la) {
			(void)app_special(la, GUI_KEY_RIGHT);
			wm_render(&screen);
			(void)app_key(la, ' ');
			wm_render(&screen);
			(void)app_special(la, GUI_KEY_DOWN);
			wm_render(&screen);
			(void)app_key(la, ' ');
			wm_render(&screen);
		}
		if (pa) {
			static const int seq[] = { EK_RIGHT, EK_RIGHT, EK_RIGHT, EK_DOWN, EK_DOWN, '2', EK_LEFT,
						   EK_LEFT, EK_LEFT, EK_LEFT, EK_UP, '3', EK_UP, EK_RIGHT, EK_RIGHT };
			for (unsigned i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
				if (seq[i] < 10)
					(void)app_special(pa, seq[i] == EK_UP ? GUI_KEY_UP : seq[i] == EK_DOWN ?
							  GUI_KEY_DOWN : seq[i] == EK_LEFT ? GUI_KEY_LEFT : GUI_KEY_RIGHT);
				else
					(void)app_key(pa, (char)seq[i]);
				wm_render(&screen);
			}
		}
		free(sfb);
	} else if (cinder_scene) {
		/* a compiled Cinder app in its own window, beside the shell that lists /Apps */
		type("ls /Apps");
		struct wm_window *sh = wm_find(shell_window());
		if (sh) {
			sh->x = 6;
			sh->y = 6;
			sh->w = 290;
			sh->h = 260;
		}
		struct app *c = app_open_cinder(vfs_find("/Apps/demo.cin"));
		if (c && wm_find(c->win)) {
			struct wm_window *w = wm_find(c->win);
			w->x = 306;
			w->y = 6;
			w->w = 520;
			w->h = 560;
			/* run it again now that the window has its real size, so the output is laid
			 * out for the window the picture shows */
			(void)app_special(c, GUI_KEY_ENTER);
		}
		{
			char line[80];
			snprintf(line, sizeof(line), "Cinder: /Apps/demo.cin ran %u steps",
				  c ? c->steps : 0u);
			wm_set_status(line);
		}
	} else if (loop_scene) {
		/* a real PE .exe running its own message loop: the window is the one the program
		 * opened with user32!CreateWindowExW, and the shell beside it lists the imports
		 * that made that possible */
		type("peimports");
		static const unsigned keys[] = { 'A', 'B', 'C' };
		struct win32_result r;
		win32_pending_keys(keys, 3);
		if (win32_run(builtin_testloop, builtin_testloop_size, &r)) {
			struct wm_window *sh = wm_find(shell_window());
			if (sh) {
				sh->x = 6;
				sh->y = 6;
				sh->w = 604;
				sh->h = 336;
			}
			struct wm_window *lw = NULL;
			for (unsigned z = 0; z < wm_count(); z++)
				if (!strcmp(wm_at(z)->title, "Emberix Loop"))
					lw = wm_at(z);
			if (lw) {
				lw->x = 616;
				lw->y = 6;
				lw->w = 380;
				lw->h = 336;
			}
			char line[96];
			snprintf(line, sizeof(line),
				 "Win32: %u keys, %u chars, %u dispatched, quit %u, exit %d",
				 r.keys, r.chars, r.dispatched, r.quit_code, r.exit_code);
			wm_set_status(line);
		}
	} else if (note_scene) {
		type("ver");
		static const unsigned typed[] = {
			'E','m','b','e','r','i','x',' ','N','o','t','e','p','a','d', 0x0D,
			'a',' ','W','i','n','3','2',' ','p','r','o','g','r','a','m', 0x0D,
			'i','n',' ','i','t','s',' ','o','w','n',' ','w','o','r','d','s',':', 0x0D,
			0x0D,
			' ',' ','-',' ','a',' ','r','e','a','l',' ','m','e','s','s','a','g','e', 0x0D,
			' ',' ',' ',' ','l','o','o','p',' ','a','n','d',' ','a',' ','m','e','n','u',' ','b','a','r', 0x0D,
			' ',' ','-',' ','G','D','I',' ','t','e','x','t',' ','o','n',' ','a',' ','p','a','g','e', 0x0D,
			' ',' ','-',' ','k','e','y','s',' ','t','y','p','e','d',' ','i','n','t','o',' ','i','t','.', 0x0D,
			0x0D,
			'T','h','i','s',' ','w','i','n','d','o','w',' ','i','s',' ','t','h','e', 0x0D,
			'p','r','o','g','r','a','m',' ','p','a','i','n','t','i','n','g',' ','i','t','s','e','l','f','.'
		};
		struct win32_result r;
		win32_pending_keys(typed, (unsigned)(sizeof(typed) / sizeof(typed[0])));
		win32_pending_clicks(NULL, 0);
		if (win32_run(builtin_testnotepad, builtin_testnotepad_size, &r)) {
			struct wm_window *sh = wm_find(shell_window());
			if (sh) {
				sh->x = 6;
				sh->y = 400;
				sh->w = 604;
				sh->h = 250;
			}
			for (unsigned z = 0; z < wm_count(); z++)
				if (!strcmp(wm_at(z)->title, "Emberix Notepad")) {
					struct wm_window *nw = wm_at(z);
					nw->x = 30;
					nw->y = 30;
					nw->w = 600;
					nw->h = 340;
				}
			char line[96];
			snprintf(line, sizeof(line), "Win32: %u keys typed into a real .exe, exit %d",
				 r.chars, r.exit_code);
			wm_set_status(line);
		}
	} else if (glcube_scene) {
		/* a real .exe drawing through opengl32.dll: the window is the one the program opened,
		 * and every pixel in it came through the gate, the float ABI and the software
		 * rasteriser, in that order */
		type("peimports");
		struct win32_result r;
		if (win32_run(builtin_testglcube, builtin_testglcube_size, &r)) {
			struct wm_window *sh = wm_find(shell_window());
			if (sh) {
				sh->x = 6;
				sh->y = 6;
				sh->w = 604;
				sh->h = 336;
			}
			for (unsigned z = 0; z < wm_count(); z++)
				if (!strcmp(wm_at(z)->title, "Emberix OpenGL")) {
					struct wm_window *cw = wm_at(z);
					cw->x = 616;
					cw->y = 6;
					cw->w = 236;
					cw->h = 336;
				}
			char line[96];
			snprintf(line, sizeof(line),
				 "Win32: a .exe opened this window and draws it through opengl32.dll");
			wm_set_status(line);
		}
	} else if (ring3_scene) {
		/* ring 3: the two programs that write outside their own arena, and the command that
		 * runs a PE in its own Cup. On the host this stops at the policy line. */
		struct wm_window *sh = wm_find(shell_window());
		if (sh) {
			sh->x = 6;
			sh->y = 6;
			sh->w = 700;
			sh->h = 620;
		}
		type("ls /Apps");
		type("exe3 /Apps/fault-low.exe");
		type("exe3 /Apps/fault-kernel.exe");
		wm_set_status("Ring 3: exe3 runs a PE in its own Cup; a fault kills the program, not the kernel");
	} else if (aero_scene) {
		/* Three windows at once: the shell in front with the keyboard, a text window behind
		 * it, and the appearance panel at the right, so the shot shows a focused frame, an
		 * unfocused one, the taskbar with three lit buttons and the caption buttons with the
		 * close one under the pointer. */
		struct wm_window *sh = wm_find(shell_window());
		if (sh) {
			sh->x = 24;
			sh->y = 24;
			sh->w = 560;
			sh->h = 280;
		}
		type("ver");
		type("ls /Home");
		type("help");
		struct app *nt = app_open_path(vfs_find("/Home/notes.txt"));
		if (nt) {
			struct wm_window *nw = wm_find(nt->win);
			if (nw) {
				nw->x = 40;
				nw->y = 330;
				nw->w = 330;
				nw->h = 190;
			}
		}
		struct app *st = app_open_settings();
		if (st) {
			struct wm_window *sw = wm_find(st->win);
			if (sw) {
				sw->x = 390;
				sw->y = 110;
				sw->w = 450;
				sw->h = 520;
			}
		}
		/* the pointer on the close button of the focused window, so the hover state is in
		 * the picture rather than described */
		if (st) {
			int cx, cy, cw, ch;
			if (wm_caption_rect(st->win, 2, &cx, &cy, &cw, &ch))
				wm_mouse_move(cx + cw / 2, cy + ch / 2);
		}
		wm_set_status("Hearth: three windows, the shell has the keyboard");
	} else if (panel_scene) {
		/* the appearance panel alone: radios, check boxes, a text field and two buttons */
		struct app *st = app_open_settings();
		if (st) {
			struct wm_window *sw = wm_find(st->win);
			if (sw) {
				sw->x = 260;
				sw->y = 30;
				sw->w = 480;
				sw->h = 520;
			}
		}
		wm_mouse_move(20, 700);
		wm_set_status("Settings: click a theme, a version or an effect; OK closes");
	} else if (shell_scene) {
		/* the shell as a shell: a pipeline, a redirect read back through another pipe, a
		 * variable, an alias, and a script run line by line */
		struct wm_window *sh = wm_find(shell_window());
		if (sh) {
			sh->x = 6;
			sh->y = 6;
			sh->w = 700;
			sh->h = 620;
		}
		type("echo one two three | wc");
		type("echo keep me > /Home/note.txt");
		type("echo and me too >> /Home/note.txt");
		type("cat /Home/note.txt | grep me");
		type("X=42");
		type("echo the answer is $X");
		type("alias ll=ls");
		type("ll /Home");
		type("echo Y=7 > /Home/script.sh");
		type("echo echo Y is $Y >> /Home/script.sh");
		type("source /Home/script.sh");
		wm_set_status("Shell: pipes, > and >>, $variables, aliases, source");
	} else if (wget_scene) {
		struct wm_window *sh = wm_find(shell_window());
		if (sh) {
			sh->x = 6;
			sh->y = 6;
			sh->w = 760;
			sh->h = 620;
		}
		type("help wget");
		type("wget http://example.com/probe.bin");
		type("wget https://example.com/probe.bin");
		wm_set_status("Shell: wget - HTTP to the disk, then the md5 of what landed");
	} else if (brand_scene) {
		/* the mark where a person meets it: the about panel, the sidebar card, the taskbar orb
		 * and the version label over the desktop */
		struct app *ab = app_open_about();
		if (ab) {
			struct wm_window *bw = wm_find(ab->win);
			if (bw) {
				bw->x = 150;
				bw->y = 90;
				bw->w = 480;
				bw->h = 250;
			}
		}
		wm_set_status("The mark: taskbar orb, sidebar, about panel, version label");
	} else if (desk_scene) {
		/* the desktop alone: no windows at all, so the wallpaper, the watermark, the taskbar
		 * and the sidebar card are the whole picture */
		wm_close(shell_window());
		wm_set_status("Emberix " EMBERIX_VERSION " - host-rendered, not booted");
	} else if (files_scene) {
		/* Files alone, left open on the system libraries */
		wm_close(shell_window());
		struct app *fm = app_open_files(vfs_find("/System/Libraries"));
		if (fm && wm_find(fm->win)) {
			struct wm_window *w = wm_find(fm->win);
			w->x = 60;
			w->y = 70;
			w->w = 620;
			w->h = 440;
			app_redraw(fm);     /* the list is painted to the window it is in */
		}
		wm_set_status("Files: /System/Libraries");
	} else if (!games && !run_exe) {
	type("ver");
	type("dlls");
	type("resolve kernel32.dll CreateFileW");
	type("pe /System/Libraries/test.dll");

	/* arrange the windows so the picture shows what each one is */
	struct wm_window *sh = (games || run_exe) ? NULL : wm_find(shell_window());
	if (sh) {
		sh->x = 6;
		sh->y = 6;
		sh->w = 612;          /* the work area: the screen less the sidebar */
		sh->h = 244;
	}
	struct app *fm = (games || run_exe) ? NULL : app_open_files(vfs_find("/System/Libraries"));
	if (fm && wm_find(fm->win)) {
		struct wm_window *w = wm_find(fm->win);
		w->x = 6;
		w->y = 256;
		w->w = 300;
		w->h = 200;
	}
	struct app *vw = (games || run_exe) ? NULL : app_open_path(vfs_find("/Media/wall.png"));
	if (vw && wm_find(vw->win)) {
		struct wm_window *w = wm_find(vw->win);
		w->x = 312;
		w->y = 256;
		w->w = 306;
		w->h = 200;
	}
	/* the error the whole layer exists to get right: a library that is not here */
	struct app *dlg = (run_exe || start_menu || cinder_scene) ? NULL :
		app_dialog("Program", "demo of a missing DLL: app.exe: kernel32.dll, error 126 (ERROR_MOD_NOT_FOUND)");
	if (dlg && wm_find(dlg->win)) {
		struct wm_window *w = wm_find(dlg->win);
		w->x = 6;
		w->y = 436;
		w->w = 560;
		w->h = 124;
	}
	}

	if (glass_scene) {
		/* The opening animation, stepped to a chosen moment: the frames a person would see
		 * while the window grows. The dialog is opened here and then ticked, so the strip shows
		 * the same animation the desktop runs. */
		wm_set_animations(true);
		wm_tick(0);
		(void)app_dialog("Opening", "a window that is still growing");
		wm_tick((uint64_t)(argc > 4 ? (unsigned)atoi(argv[4]) : 1000));
	}

	uint32_t *fb = malloc((size_t)W * H * 4);
	if (!fb) {
		fprintf(stderr, "no memory\n");
		return 1;
	}
	struct surface s;
	surf_init(&s, fb, W, H, W);
	/* the pointer, where a person would have left it after reading the shell */
	wm_cursor_show(!(desk_scene || files_scene || shell_scene || brand_scene || start_menu ||
			 mines));
	wm_mouse_move(430, 180);
	if (hover_scene) {
		startmenu_open();
		wm_cursor_show(true);
		wm_mouse_move(300, 414);   /* over Settings, three rows into the right pane */
	} else if (barmenu_scene) {
		/* the bar's own right-click menu: the last piece of the taskbar, and the only menu that
		 * is drawn over the bar it belongs to */
		contextmenu_open_taskbar(400, 585);
		{
			/* The menu belongs to the bar, so it must hang just above it: its bottom edge a
			 * couple of pixels clear of the bar's top, not floating in the middle of the
			 * desktop and not sitting on the bar. Measured, not eyeballed. */
			int bx = 0, by = 0, bw = 0, bh = 0, wx = 0, wy = 0, ww = 0, wh = 0;
			wm_taskbar_rect(&bx, &by, &bw, &bh);
			int mw = contextmenu_window();
			struct wm_window *m = mw ? wm_find(mw) : NULL;
			if (!m) {
				fprintf(stderr, "bar menu failed: no menu window\n");
				return 1;
			}
			wx = m->x; wy = m->y; ww = m->w; wh = m->h;
			int gap = by - (wy + wh);
			fprintf(stderr, "bar %d,%d %dx%d  menu %d,%d %dx%d  gap %d\n",
				bx, by, bw, bh, wx, wy, ww, wh, gap);
			if (gap < 1 || gap > 4) {
				fprintf(stderr, "bar menu failed: %d px between the menu and the bar\n", gap);
				return 1;
			}
		}
		wm_cursor_show(true);
		wm_mouse_move(300, 300);
	} else if (start_menu) {
		/* the Start menu open, three rows down, the way a person leaves it mid-reach. It is
		 * opened last so it is on top, the way it is when a person actually clicks Start. */
		startmenu_open();
		startmenu_key(GUI_KEY_DOWN);
		startmenu_key(GUI_KEY_DOWN);
		startmenu_key(GUI_KEY_DOWN);
	}
	if (glcube_scene) {
		/* the program turns the cube a little on every paint, so three more frames put it at an
		 * angle where the side faces show */
		for (int k = 0; k < 3; k++)
			wm_render(&s);
		uint64_t verts = 0, tris = 0;
		glapi_counts(&verts, &tris);
		char line[96];
		snprintf(line, sizeof(line), "Win32: %llu triangles through opengl32.dll",
			 (unsigned long long)tris);
		wm_set_status(line);
	}
	wm_render(&s);

	if (gl_scene) {
		/* The software rasteriser drawing a cube at three angles, straight into the frame
		 * buffer the desktop uses, through the same calls the kernel makes. */
		static int32_t zb[1024 * 720];
		struct gl_ctx g;
		gl_init(&g, &s, zb);
		surf_clip_reset(&s);
		gl_clear(&g, gui_rgb(14, 16, 22));
		int panel = W / 3;
		for (int k = 0; k < 3; k++) {
			/* a square viewport, so the cube is not stretched */
			gl_viewport(&g, k * panel + (panel - 300) / 2, 150, 300, 300);
			/* the depth buffer belongs to the viewport, so each panel clears its own */
			gl_clear(&g, gui_rgb(14, 16, 22));
			gl_matrix_mode(&g, GL_PROJECTION);
			gl_load_identity(&g);
			gl_frustum(&g, -FX_ONE / 2, FX_ONE / 2, -FX_ONE / 2, FX_ONE / 2, FX_ONE, 8 * FX_ONE);
			gl_matrix_mode(&g, GL_MODELVIEW);
			gl_load_identity(&g);
			gl_translate(&g, 0, 0, -22 * FX_ONE / 10);
			gl_rotate(&g, 1, 15 + k * 30);
			gl_rotate(&g, 0, 18);
			mkshot_cube(&g, 58 * FX_ONE / 100);
			char label[48];
			snprintf(label, sizeof(label), "turned %d degrees about y", 15 + k * 30);
			gui_text(&s, k * panel + 12, 40, label, strlen(label), gui_rgb(225, 228, 236),
				 GUI_TRANSPARENT);
		}
		char line[96];
		snprintf(line, sizeof(line),
			 "OpenGL subset: %u triangles through one software rasteriser, depth tested",
			 gl_triangles(&g));
		gui_fill_rect(&s, 0, H - 26, W, 26, gui_rgb(28, 30, 36));
		gui_text(&s, 10, H - 22, line, strlen(line), gui_rgb(230, 232, 238), GUI_TRANSPARENT);
	}


	FILE *f = fopen(out, "wb");
	if (!f) {
		fprintf(stderr, "cannot write %s\n", out);
		return 1;
	}
	fprintf(f, "P6\n%d %d\n255\n", W, H);
	for (size_t i = 0; i < (size_t)W * H; i++) {
		uint32_t p = fb[i];
		unsigned char rgb[3] = { (unsigned char)((p >> 16) & 0xFF),
					 (unsigned char)((p >> 8) & 0xFF),
					 (unsigned char)(p & 0xFF) };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
	free(fb);
	printf("mkshot: %s, theme %s, %u windows, %d x %d\n", out, theme_current()->name,
	       wm_count(), W, H);
	return 0;
}
