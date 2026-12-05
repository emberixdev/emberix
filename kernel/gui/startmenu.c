/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Start menu.
 *
 * A window that lists what the desktop can open, drawn with the icons from the shared icon
 * file, moved through with the arrow keys and entered with Enter, and clicked with the mouse.
 * It opens from the Start button and from the Windows key, and it closes when it runs something
 * or when Escape is pressed.
 *
 * The menu is deliberately not an app in apps.c: it has no document, no file and no state worth
 * keeping. It is a window with a paint callback and a click hook, which is all the window
 * manager needs to give it.
 */
#include <kernel.h>
#include "startmenu.h"
#include "apps.h"
#include "icons.h"
#include "theme.h"
#include "surface.h"
#include "text.h"
#include "wm.h"
#include "shell.h"
#include "text.h"
#include "../fs/vfs.h"

#define MENU_W 210
#define MENU_ROW 22

enum menu_action {
	MENU_SHELL = 0,
	MENU_FILES,
	MENU_SETTINGS,
	MENU_MINES,
	MENU_SNAKE,
	MENU_LIGHTS,
	MENU_ABOUT,
	MENU_CLOSE,
	MENU_APP,
};

/* The menu is built when it opens, not compiled in: a program is a file in the tree, so the rows
 * are the tree's rows. Every compiled Cinder app in /Apps gets a row of its own, which is how a
 * program that was dropped there appears on the desktop. */
#define MENU_MAX_ROWS 24

struct menu_row {
	const char *label;
	enum gui_icon icon;
	enum menu_action action;
	int app;                        /* MENU_APP: the node in /Apps */
};

static struct menu_row menu_rows[MENU_MAX_ROWS];
static unsigned nrows;

static int menu_win;
static int sel;

static bool ends_with_cin(const char *name)
{
	size_t n = strlen(name);
	return n > 4 && name[n - 4] == '.' && name[n - 3] == 'c' && name[n - 2] == 'i' &&
	       name[n - 1] == 'n';
}

static void menu_add(const char *label, enum gui_icon icon, enum menu_action action, int app)
{
	if (nrows >= MENU_MAX_ROWS)
		return;
	menu_rows[nrows].label = label;
	menu_rows[nrows].icon = icon;
	menu_rows[nrows].action = action;
	menu_rows[nrows].app = app;
	nrows++;
}

static void menu_build(void)
{
	nrows = 0;
	menu_add("Hearth Shell", ICON_MARK, MENU_SHELL, -1);
	menu_add("Files", ICON_FOLDER, MENU_FILES, -1);
	menu_add("Settings", ICON_PROGRAM, MENU_SETTINGS, -1);
	menu_add("Minesweeper", ICON_PROGRAM, MENU_MINES, -1);
	menu_add("Snake", ICON_PROGRAM, MENU_SNAKE, -1);
	menu_add("Lights Out", ICON_PROGRAM, MENU_LIGHTS, -1);
	int apps = vfs_find("/Apps");
	for (int c = apps >= 0 ? vfs_first_child(apps) : -1; c >= 0; c = vfs_next_sibling(c)) {
		if (vfs_is_dir(c) || !ends_with_cin(vfs_name(c)))
			continue;
		menu_add(vfs_name(c), ICON_PROGRAM, MENU_APP, c);
	}
	menu_add("About Emberix", ICON_LIBRARY, MENU_ABOUT, -1);
	menu_add("Close menu", ICON_FILE, MENU_CLOSE, -1);
}

unsigned startmenu_rows(void)
{
	return nrows;
}

const char *startmenu_row_label(unsigned i)
{
	return i < nrows ? menu_rows[i].label : NULL;
}

int startmenu_row_app(unsigned i)
{
	return i < nrows ? menu_rows[i].app : -1;
}

/* The right-click menu: a second list in the same window class, with its own items. It is not
 * the Start menu with different labels because what it does is different - it acts on the
 * desktop rather than opening things - and a menu that does two jobs badly is worse than two
 * small menus. */
enum ctx_item { CTX_SHELL = 0, CTX_THEME, CTX_REFRESH, CTX_ABOUT, CTX_COUNT };

static const char *const ctx_labels[CTX_COUNT] = {
	"New shell", "Next theme", "Refresh desktop", "Properties",
};

static int ctx_win, ctx_sel;

static void ctx_click(void *ctx, int cx, int cy);

int startmenu_window(void)
{
	return menu_win;
}

bool startmenu_active(void)
{
	return menu_win != 0 && wm_find(menu_win) != NULL;
}

static void ctx_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	(void)ctx;
	const struct gui_theme *t = theme_current();
	int rows = h / MENU_ROW;
	if (rows > CTX_COUNT)
		rows = CTX_COUNT;
	for (int i = 0; i < rows; i++) {
		int ry = y + i * MENU_ROW;
		if (i == ctx_sel)
			gui_fill_rect(s, x, ry, w, MENU_ROW, t->accent);
		const struct image *ic = icon_image(i == CTX_THEME ? ICON_PICTURE : ICON_PROGRAM);
		int tx = x + 4;
		if (ic->px) {
			gui_blit_image(s, ic, x + 4, ry + (MENU_ROW - 16) / 2, 16, 16);
			tx = x + 24;
		}
		fnt_draw(s, &font_ui, tx, ry + (MENU_ROW - font_ui.line_height) / 2, ctx_labels[i],
			 strlen(ctx_labels[i]), i == ctx_sel ? t->accent_text : t->window_text);
	}
}

static void ctx_run(int item)
{
	switch (item) {
	case CTX_SHELL:
		shell_start();
		break;
	case CTX_THEME: {
		unsigned next = (theme_current_index() + 1) % theme_count();
		(void)theme_select(next);
		break;
	}
	case CTX_REFRESH:
		wm_set_status("desktop refreshed");
		break;
	case CTX_ABOUT:
		(void)app_open_about();
		break;
	default:
		break;
	}
	contextmenu_close();
}

void contextmenu_close(void)
{
	if (ctx_win) {
		int id = ctx_win;
		ctx_win = 0;
		wm_close(id);
	}
}

bool contextmenu_active(void)
{
	return ctx_win != 0 && wm_find(ctx_win) != NULL;
}

int contextmenu_window(void)
{
	return ctx_win;
}

void contextmenu_open(int x, int y)
{
	contextmenu_close();
	/* The window's height has to hold the title bar, the frame and the padding as well as the
	 * rows: without them the last two rows fell off the bottom of the window and were never
	 * drawn - which is how "About Emberix" and "Close menu" went missing. */
	/* a menu has no title bar: its height is its rows, the pane margin and the footer */
	int h = MENU_ROW * CTX_COUNT + 8 + WM_MENU_FOOT;
	if (y + h > wm_screen_height() - WM_TASKBAR_H)
		y = wm_screen_height() - WM_TASKBAR_H - h - 2;
	if (y < 2)
		y = 2;
	if (x + MENU_W > wm_screen_width())
		x = wm_screen_width() - MENU_W - 2;
	struct wm_window *w = wm_open("Menu", x, y, MENU_W, h, 0, true);
	if (!w)
		return;
	wm_set_no_buttons(w, true);
	wm_set_chromeless(w, true);
	int mx = 0, my = 0, mw = 0, mh = 0;
	wm_content_rect(w, &mx, &my, &mw, &mh);
	while ((unsigned)((mh - WM_PAD) / MENU_ROW) < CTX_COUNT &&
	       w->y + w->h + MENU_ROW <= wm_screen_height() - WM_TASKBAR_H) {
		w->h += MENU_ROW;
		w->ah = w->h;
		wm_content_rect(w, &mx, &my, &mw, &mh);
	}
	ctx_win = w->id;
	ctx_sel = 0;
	wm_set_paint(w, ctx_paint, NULL);
	wm_set_click(w, ctx_click, NULL);
}

static void menu_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	(void)ctx;
	const struct gui_theme *t = theme_current();
	int shown = h / MENU_ROW;
	if ((unsigned)shown > nrows)
		shown = (int)nrows;
	for (int i = 0; i < shown; i++) {
		int ry = y + i * MENU_ROW;
		if (i == sel)
			gui_fill_rect(s, x, ry, w, MENU_ROW, t->accent);
		const struct image *ic = icon_image(menu_rows[i].icon);
		int tx = x + 4;
		if (ic->px) {
			gui_blit_image(s, ic, x + 4, ry + (MENU_ROW - 16) / 2, 16, 16);
			tx = x + 24;
		}
		size_t n = strlen(menu_rows[i].label);
		fnt_draw(s, &font_ui, tx, ry + (MENU_ROW - font_ui.line_height) / 2, menu_rows[i].label, n,
			 i == sel ? t->accent_text : t->window_text);
	}
}

static void ctx_click(void *ctx, int cx, int cy)
{
	(void)ctx;
	(void)cx;
	if (!contextmenu_active())
		return;
	int row = cy / MENU_ROW;
	if (row >= 0 && row < CTX_COUNT) {
		ctx_sel = row;
		ctx_run(row);
	}
}

static void menu_click_hook(void *ctx, int cx, int cy)
{
	(void)ctx;
	startmenu_click(cx, cy);
}

static void menu_run(unsigned item)
{
	enum menu_action action = item < nrows ? menu_rows[item].action : MENU_CLOSE;
	switch (action) {
	case MENU_APP:
		if (item < nrows && menu_rows[item].app >= 0)
			(void)app_open_cinder(menu_rows[item].app);
		break;
	case MENU_SHELL:
		shell_start();
		break;
	case MENU_FILES:
		(void)app_open_files(vfs_find("/System"));
		break;
	case MENU_SETTINGS:
		(void)app_open_settings();
		break;
	case MENU_MINES:
		(void)app_open_game(GAME_MINES);
		break;
	case MENU_SNAKE:
		(void)app_open_game(GAME_SNAKE);
		break;
	case MENU_LIGHTS:
		(void)app_open_game(GAME_LIGHTS);
		break;
	case MENU_ABOUT:
		(void)app_open_info("About Emberix",
				    "Emberix " EMBERIX_VERSION ": a small system of its own. "
				    "Hearth is its desktop; Cinder is its language.");
		break;
	case MENU_CLOSE:
	default:
		break;
	}
	startmenu_close();
}

void startmenu_close(void)
{
	if (menu_win) {
		int id = menu_win;
		menu_win = 0;
		wm_close(id);
	}
}

void startmenu_open(void)
{
	if (startmenu_active()) {
		startmenu_close();
		return;
	}
	menu_build();
	int screen_h = wm_screen_height();
	int h = MENU_ROW * (int)nrows + 8 + WM_MENU_FOOT;
	/* opened at the top and moved down once its height is known: a menu that starts at the
	 * taskbar has nowhere to grow, and the last rows fell off the bottom */
	int was_focused = wm_focused() ? wm_focused()->id : 0;
	struct wm_window *w = wm_open("Start", 6, 4, MENU_W, h, 0, true);
	if (!w)
		return;
	/* It belongs to the shell, not to the user: no taskbar button, no window-list entry, no
	 * frame, above everything, and the keys stay where the user was typing. */
	wm_set_overlay(w, true);
	wm_set_overlay_dismiss(startmenu_close);
	if (was_focused)
		wm_focus_window(was_focused);
	wm_set_no_buttons(w, true);     /* every row is a menu row: no OK button */
	wm_set_chromeless(w, true);     /* a menu is a pane of glass, not a framed window */
	/* How much of a window is frame and title bar is the manager's business, not this file's:
	 * ask it for the content height, and grow a row at a time until every row fits. */
	int limit = screen_h - WM_TASKBAR_H;
	int cx = 0, cy = 0, cw = 0, ch = 0;
	wm_content_rect(w, &cx, &cy, &cw, &ch);
	while ((unsigned)((ch - WM_PAD) / MENU_ROW) < nrows && w->h + MENU_ROW <= limit - 4) {
		w->h += MENU_ROW;
		w->ah = w->h;
		wm_content_rect(w, &cx, &cy, &cw, &ch);
	}
	w->y = limit - w->h - 4 > 4 ? limit - w->h - 4 : 4;
	w->ay = w->y;
	menu_win = w->id;
	sel = 0;
	wm_set_paint(w, menu_paint, NULL);
	wm_set_click(w, menu_click_hook, NULL);
}

/* A key in the menu: the arrows move, Enter runs, Escape closes. */
bool startmenu_key(enum gui_key k)
{
	if (!startmenu_active())
		return false;
	if (k == GUI_KEY_UP) {
		sel = sel > 0 ? sel - 1 : (int)nrows - 1;
		return true;
	}
	if (k == GUI_KEY_DOWN) {
		sel = (sel + 1) % (int)nrows;
		return true;
	}
	if (k == GUI_KEY_ENTER) {
		menu_run(sel);
		return true;
	}
	if (k == GUI_KEY_ESC) {
		startmenu_close();
		return true;
	}
	return false;
}

bool contextmenu_key(enum gui_key k)
{
	if (!contextmenu_active())
		return false;
	if (k == GUI_KEY_UP) {
		ctx_sel = ctx_sel > 0 ? ctx_sel - 1 : CTX_COUNT - 1;
		return true;
	}
	if (k == GUI_KEY_DOWN) {
		ctx_sel = (ctx_sel + 1) % CTX_COUNT;
		return true;
	}
	if (k == GUI_KEY_ENTER) {
		ctx_run(ctx_sel);
		return true;
	}
	if (k == GUI_KEY_ESC) {
		contextmenu_close();
		return true;
	}
	return false;
}

/* A click inside the menu: the row under the pointer runs. */
void startmenu_click(int cx, int cy)
{
	if (!startmenu_active())
		return;
	int row = cy / MENU_ROW;
	if (row < 0 || (unsigned)row >= nrows)
		return;
	sel = row;
	menu_run((unsigned)row);
	(void)cx;
}

/* Run a row by number, for the tests: the same path a click takes. */
bool startmenu_run_row(unsigned i)
{
	if (i >= nrows)
		return false;
	sel = (int)i;
	menu_run(i);
	return true;
}
