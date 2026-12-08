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

#include "mark.h"
#include "menuconf.h"

/* The right-click menu keeps its own one-column size; it is not the start menu. */
#define CTX_W 210
#define CTX_ROW 22
#define CTX_PADV 3                  /* the panel's padding above and below the items */
#define CTX_SHADOW 3                /* the shadow's thickness, out to the right and the bottom */

/* The menu's numbers and its list live in menuconf.c: this file draws them and carries no
 * number of its own. */
#define MENU_MAX_ROWS 40
#define MENU_MAX_APPS 8

struct menu_row {
	const char *label;
	const char *sub;
	enum gui_icon icon;
	enum menu_action action;
	int app;
	unsigned flags;
};

struct menu_box { int x, y, w, h; };

static struct menu_row menu_rows[MENU_MAX_ROWS];
static unsigned nrows;
static struct menu_box row_box[MENU_MAX_ROWS];
static bool row_shown[MENU_MAX_ROWS];
static char app_labels[MENU_MAX_APPS][40];
static unsigned app_count;
static bool all_programs;
static int menu_win;
static int sel;

/* The colours, from the same 1:1 capture the geometry came from. */
#define SM_HEADER_TOP    0x1666CEu
#define SM_HEADER_BOTTOM 0x428EEAu
#define SM_FOOTER_TOP    0x438BE4u
#define SM_FOOTER_BOTTOM 0x0C56C0u
#define SM_PANE_RIGHT    0xD3E5FAu
#define SM_SEPARATOR     0x0A246Au
#define SM_LEFT_TEXT     0x0A1A2Eu
#define SM_SUB_TEXT      0x5A6A7Eu
#define SM_SEL_FILL      0x2F71CDu
#define SM_HOVER_FILL    0x5A9BE8u
#define SM_HOVER_EDGE    0x1C60C8u
#define SM_ARROW_GREEN   0x41C241u

static bool ends_with_cin(const char *name)
{
	size_t n = strlen(name);
	return n > 4 && name[n - 4] == '.' && name[n - 3] == 'c' && name[n - 2] == 'i' &&
	       name[n - 1] == 'n';
}


static void menu_add_row(const char *label, const char *sub, enum gui_icon icon,
			 enum menu_action action, int app, unsigned flags)
{
	if (nrows >= MENU_MAX_ROWS)
		return;
	struct menu_row *r = &menu_rows[nrows++];
	r->label = label;
	r->sub = sub;
	r->icon = icon;
	r->action = action;
	r->app = app;
	r->flags = flags;
}

static void menu_build(void)
{
	nrows = 0;
	app_count = 0;
	for (unsigned i = 0; i < menu_entry_count; i++) {
		const struct menu_entry *e = &menu_entries[i];
		menu_add_row(e->label, e->sub, e->icon, e->action, -1, e->flags);
	}
	/* one row per compiled program in the tree, under All Programs */
	int apps = vfs_find("/Apps");
	for (int c = apps >= 0 ? vfs_first_child(apps) : -1;
	     c >= 0 && app_count < MENU_MAX_APPS; c = vfs_next_sibling(c)) {
		if (vfs_is_dir(c) || !ends_with_cin(vfs_name(c)))
			continue;
		const char *name = vfs_name(c);
		size_t k = 0;
		while (name[k] && k + 1 < sizeof(app_labels[0])) {
			app_labels[app_count][k] = name[k];
			k++;
		}
		app_labels[app_count][k] = '\0';
		menu_add_row(app_labels[app_count], NULL, ICON_PROGRAM, MENU_APP, c,
			     MENU_E_LEFT | MENU_E_APPS);
		app_count++;
	}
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

/* The bar's own menu. XP's has four items and only one of them has anything behind it here, so it
 * carries the one: a menu built to be filled later is a menu that gets rebuilt. The machinery is
 * the desktop menu's, a second list rather than a second mechanism. */
static const char *const tb_labels[] = { "Lock the Taskbar" };
#define TB_COUNT ((int)(sizeof(tb_labels) / sizeof(tb_labels[0])))

static const char *const *ctx_items = ctx_labels;
static int ctx_n = CTX_COUNT;
static bool ctx_on_bar;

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

/* A tick in the row's own ink, two strokes thick, the shape the checkboxes use. */
static void ctx_tick(struct surface *s, int x, int y, uint32_t ink)
{
	for (int d = 0; d < 2; d++) {
		gui_line(s, x + 3, y + 7 + d, x + 6, y + 10 + d, ink);
		gui_line(s, x + 6, y + 10 + d, x + 11, y + 3 + d, ink);
	}
}

static void ctx_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	(void)ctx;
	const struct gui_theme *t = theme_current();
	/* The panel, its border and its shadow, then the rows inside the padding. A theme that names
	 * no menu colours gets its window colours and its accent, which is what every theme did
	 * before there was a menu entry to ask for. */
	uint32_t bg = t->menu_bg ? t->menu_bg : t->window_bg;
	uint32_t bd = t->menu_border ? t->menu_border : t->frame;
	uint32_t txt = t->menu_text ? t->menu_text : t->window_text;
	uint32_t sel_top = t->menu_sel_top ? t->menu_sel_top : t->accent;
	uint32_t sel_lo = t->menu_sel_bottom ? t->menu_sel_bottom : t->accent;
	uint32_t sel_txt = t->menu_sel_text ? t->menu_sel_text : t->accent_text;
	uint32_t shadow = t->menu_shadow ? t->menu_shadow : 0x000000u;
	const int pw = w - CTX_SHADOW, ph = h - CTX_SHADOW;
	gui_fill_rect(s, x + pw, y + CTX_SHADOW, CTX_SHADOW, ph, shadow);
	gui_fill_rect(s, x + CTX_SHADOW, y + ph, pw, CTX_SHADOW, shadow);
	gui_fill_rect(s, x, y, pw, ph, bg);
	gui_hline(s, x, y, pw, bd);
	gui_hline(s, x, y + ph - 1, pw, bd);
	gui_vline(s, x, y, ph, bd);
	gui_vline(s, x + pw - 1, y, ph, bd);

	int rows = (h - CTX_PADV * 2 - CTX_SHADOW) / CTX_ROW;
	if (rows > ctx_n)
		rows = ctx_n;
	for (int i = 0; i < rows; i++) {
		int ry = y + CTX_PADV + i * CTX_ROW;
		if (i == ctx_sel)
			for (int gy = 0; gy < CTX_ROW; gy++)
				gui_fill_rect(s, x + 1, ry + gy, pw - 2, 1,
					      gui_mix(sel_top, sel_lo,
						      CTX_ROW > 1 ? (unsigned)gy * 255u / (unsigned)(CTX_ROW - 1) : 0,
						      255));
		/* The bar's menu has no icons: it is a short menu of state, and XP's taskbar menu shows
		 * a check gutter where its desktop menu shows pictures. Drawing an icon there put one
		 * between the tick and the label, which no menu on the target ever does. */
		const struct image *ic = ctx_on_bar ? NULL : icon_image(i == CTX_THEME ? ICON_PICTURE
										 : ICON_PROGRAM);
		int tx = x + 4;
		if (ic && ic->px) {
			gui_blit_image(s, ic, x + 4, ry + (CTX_ROW - 16) / 2, 16, 16);
			tx = x + 24;
		}
		uint32_t ink = i == ctx_sel ? sel_txt : txt;
		/* A tick against the state the item reports, drawn from the same call that reads it,
		 * so the mark can never disagree with what the item would do. The bar's menu keeps a
		 * check gutter and the label is shifted by it in both states, so the label does not
		 * jump when the tick appears - the first version drew the tick on top of the label. */
		int label_x = tx;
		if (ctx_on_bar) {
			label_x = tx + 18;
			if (i == 0 && wm_taskbar_locked())
				ctx_tick(s, tx, ry, ink);
		}
		fnt_draw(s, &font_ui, label_x, ry + (CTX_ROW - font_ui.line_height) / 2, ctx_items[i],
			 strlen(ctx_items[i]), ink);
	}
}

static void ctx_run(int item)
{
	if (ctx_on_bar) {
		/* The one item: flip the lock, and let the bar put itself back where it belongs -
		 * a locked bar keeps the thickness it had, an unlocked one can be changed again. */
		wm_taskbar_set_locked(!wm_taskbar_locked());
		wm_taskbar_reflow();
		/* the lock is a setting, so it goes back into the store: the next boot starts locked or
		 * unlocked the way this one was left */
		wm_save_registry();
		wm_set_status(wm_taskbar_locked() ? "taskbar locked" : "taskbar unlocked");
		contextmenu_close();
		return;
	}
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

static void ctx_open(int x, int y, bool on_bar)
{
	ctx_on_bar = on_bar;
	ctx_items = on_bar ? tb_labels : ctx_labels;
	ctx_n = on_bar ? TB_COUNT : CTX_COUNT;
	contextmenu_close();
	/* The window's height has to hold the title bar, the frame and the padding as well as the
	 * rows: without them the last two rows fell off the bottom of the window and were never
	 * drawn - which is how "About Emberix" and "Close menu" went missing. */
	/* a menu has no title bar: its height is its rows, the pane margin and the footer */
	int h = CTX_ROW * ctx_n + CTX_PADV * 2 + CTX_SHADOW;
	int wax = 0, way = 0, waw = 0, wah = 0;
	wm_work_area(&wax, &way, &waw, &wah);
	(void)wax; (void)waw;
	/* A menu opened on the bar opens against the bar's inner edge, whichever edge that is. The
	 * work area is not the reference: with a side dock it is narrowed by the sidebar, and a menu
	 * placed against it opened 180 px clear of the bar, floating in the middle of the desktop. */
	if (on_bar) {
		int bx = 0, by = 0, bw = 0, bh = 0;
		wm_taskbar_rect(&bx, &by, &bw, &bh);
		/* Which way to go is decided by the bar's shape, not by its top edge: a vertical bar
		 * starts at y=0 and runs the whole screen, so a top-edge test sent a right dock's menu
		 * to the top of the screen. */
		if (bw >= wm_screen_width() - 1) {          /* a horizontal bar */
			if (by <= 1)  y = by + bh + 2;          /* docked top */
			else          y = by - h - 2;           /* docked bottom */
		} else {                                    /* a vertical bar */
			if (bx <= 1)  x = bx + bw + 2;          /* docked left */
			else          x = bx - CTX_W - 2;       /* docked right */
		}
	}
	if (y + h > way + wah)
		y = way + wah - h - 2;
	if (y < 2)
		y = 2;
	if (x + CTX_W > wm_screen_width())
		x = wm_screen_width() - CTX_W - 2;
	struct wm_window *w = wm_open("Menu", x, y, CTX_W, h, 0, true);
	if (!w)
		return;
	/* A menu is exactly as tall as its rows. The manager has a floor for a titled window, and a
	 * chromeless overlay has no title to need it: without this a one-item menu was more than
	 * twice its own height and most of the panel was empty. */
	if (w->h > h) {
		w->h = h;
		w->ah = h;
	}
	if (on_bar) {
		/* A menu opened on the bar belongs against it. With a side dock the bar sits outside
		 * the work area, and the manager pulls an ordinary window back inside it - 180 px
		 * clear of the bar and floating over the wallpaper. An overlay is not an ordinary
		 * window, so its place is the one computed above. */
		w->x = x;
		w->y = y;
	}
	wm_set_no_buttons(w, true);
	wm_set_chromeless(w, true);
	/* A menu is an overlay, not a window on the desktop: the manager keeps overlays out of the
	 * task list, and it closes them when a click lands outside. Without this the menu appeared as
	 * a task button on the very bar it was opened from. */
	wm_set_overlay(w, true);
	int mx = 0, my = 0, mw = 0, mh = 0;
	wm_content_rect(w, &mx, &my, &mw, &mh);
	while ((unsigned)((mh - CTX_PADV * 2) / CTX_ROW) < (unsigned)ctx_n &&
	       w->y + w->h + CTX_ROW <= way + wah) {
		w->h += CTX_ROW;
		w->ah = w->h;
		wm_content_rect(w, &mx, &my, &mw, &mh);
	}
	ctx_win = w->id;
	ctx_sel = 0;
	wm_set_paint(w, ctx_paint, NULL);
	wm_set_click(w, ctx_click, NULL);
}

void contextmenu_open(int x, int y)
{
	ctx_open(x, y, false);
}

void contextmenu_open_taskbar(int x, int y)
{
	ctx_open(x, y, true);
}

/* One walk places every row that is shown and remembers where; the painter and the click
 * arithmetic both use it, so a click can never land where the row is not. */
static void menu_place(int w, int h)
{
	const int split = menu_setting("menu.pane.split", 190);
	const int sep = menu_setting("menu.separator", 8);
	const int footer_h = menu_setting("menu.footer.height", 41);
	const int pad = menu_setting("menu.pad", 8);
	int yl = menu_setting("menu.header.height", 60) + menu_setting("menu.pane.top", 10);
	int yr = yl;
	int fx = w - pad;
	for (unsigned i = 0; i < nrows; i++) {
		struct menu_row *r = &menu_rows[i];
		row_shown[i] = false;
		if ((r->flags & MENU_E_APPS) && !all_programs)
			continue;
		int rh;
		if (r->flags & MENU_E_FOOTER) {
			rh = footer_h - 12;
			int tw = (int)fnt_width(&font_ui, r->label, strlen(r->label)) + 8;
			fx -= tw;
			row_box[i] = (struct menu_box){ fx, h - footer_h + 6, tw, rh };
			fx -= 16;
		} else if (r->flags & MENU_E_LEFT) {
			rh = (r->flags & MENU_E_TWOLINE) ? menu_setting("menu.item.two_line", 50)
							 : menu_setting("menu.item.left.height", 40);
			/* All Programs sits on the floor of the pane, as in the reference */
			if (r->action == MENU_ALLPROGRAMS && !all_programs && h > 0) {
				int floor_y = h - footer_h - pad - rh;
				if (floor_y > yl + sep)
					yl = floor_y;
				else
					yl += sep;
			}
			row_box[i] = (struct menu_box){ 0, yl, split, rh };
			yl += rh;
		} else {
			rh = menu_setting("menu.item.height", 32);
			row_box[i] = (struct menu_box){ split, yr, w - split, rh };
			yr += rh;
			if (r->flags & MENU_E_SEP_AFTER)
				yr += sep;
		}
		row_shown[i] = true;
	}
}

static int menu_natural_height(int w)
{
	menu_place(w, 0);
	int bottom = menu_setting("menu.header.height", 60) + menu_setting("menu.pane.height", 371);
	for (unsigned i = 0; i < nrows; i++)
		if (row_shown[i] && row_box[i].y + row_box[i].h + 2 > bottom)
			bottom = row_box[i].y + row_box[i].h + 2;
	return bottom + menu_setting("menu.footer.height", 41);
}

static void menu_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	(void)ctx;
	menu_place(w, h);
	const int header_h = menu_setting("menu.header.height", 60);
	const int footer_h = menu_setting("menu.footer.height", 41);
	const int split = menu_setting("menu.pane.split", 190);
	const int icon = menu_setting("menu.icon", 24);
	const int pad = menu_setting("menu.pad", 8);
	const int sep = menu_setting("menu.separator", 8);
	const int body = h - header_h - footer_h;

	gui_fill_rect(s, x, y + header_h, split, body, 0xFFFFFFu);
	gui_fill_rect(s, x + split, y + header_h, w - split, body, SM_PANE_RIGHT);

	for (int gy = 0; gy < header_h; gy++)
		gui_fill_rect(s, x, y + gy, w, 1,
			      gui_mix(SM_HEADER_TOP, SM_HEADER_BOTTOM,
				      header_h > 1 ? gy * 255 / (header_h - 1) : 0, 255));
	const int pic = menu_setting("menu.header.picture", 48);
	/* the mask is the chosen drawing and stays exact up to 24; the header's slot is large
	 * enough that tripling the mask would show, so that size gets the vector */
	if (pic >= 48)
		mark_draw_spark48(s, x + pad, y + (header_h - pic) / 2);
	else
		mark_draw_spark(s, x + pad, y + (header_h - pic) / 2, pic);
	const char *who = menu_text("menu.header.name", "USER");
	fnt_draw(s, &font_bold, x + pad + pic + 12,
		 y + (header_h - font_bold.line_height) / 2, who, strlen(who), 0xFFFFFFu);

	const int fy = y + h - footer_h;
	for (int gy = 0; gy < footer_h; gy++)
		gui_fill_rect(s, x, fy + gy, w, 1,
			      gui_mix(SM_FOOTER_TOP, SM_FOOTER_BOTTOM,
				      footer_h > 1 ? gy * 255 / (footer_h - 1) : 0, 255));
	fnt_draw(s, &font_ui, x + pad, fy + (footer_h - font_ui.line_height) / 2,
		 "Emberix " EMBERIX_VERSION, strlen("Emberix " EMBERIX_VERSION), 0xFFFFFFu);

	int hx = 0, hy = 0;
	const bool have_pointer = wm_cursor_at(&hx, &hy);
	hx -= x;
	hy -= y;
	for (unsigned i = 0; i < nrows; i++) {
		if (!row_shown[i])
			continue;
		const struct menu_row *r = &menu_rows[i];
		const int bx = x + row_box[i].x, by = y + row_box[i].y;
		const int bw = row_box[i].w, bh = row_box[i].h;
		const bool footer = (r->flags & MENU_E_FOOTER) != 0;
		const bool on = (int)i == sel;
		/* the selected row is the Luna blue; the row under the pointer is a lighter blue
		 * with an edge, so "where I am" and "what I would run" never look the same */
		const bool hover = have_pointer && !on && hx >= row_box[i].x &&
				   hx < row_box[i].x + row_box[i].w && hy >= row_box[i].y &&
				   hy < row_box[i].y + row_box[i].h;
		if (on)
			gui_round_rect(s, bx + 2, by + 1, bw - 4, bh - 2, 3, SM_SEL_FILL,
				       SM_SEL_FILL, 255, GUI_CORNER_ALL);
		else if (hover)
			gui_round_rect(s, bx + 2, by + 1, bw - 4, bh - 2, 3, SM_HOVER_FILL,
				       SM_HOVER_EDGE, 255, GUI_CORNER_ALL);
		int tx = bx + pad;
		const struct image *ic = icon_image_at(r->icon, icon);
		if (!footer && ic && ic->px) {
			gui_blit_image(s, ic, tx, by + (bh - icon) / 2, icon, icon);
			tx += icon + 8;
		}
		const uint32_t ink = on ? 0xFFFFFFu : (footer ? 0xFFFFFFu : SM_LEFT_TEXT);
		if (r->sub) {
			fnt_draw(s, &font_bold, tx, by + 6, r->label, strlen(r->label), ink);
			fnt_draw(s, &font_ui, tx, by + 6 + font_bold.line_height + 1, r->sub,
				 strlen(r->sub), on ? 0xE8F0FAu : SM_SUB_TEXT);
		} else if (r->flags & MENU_E_BOLD) {
			fnt_draw(s, &font_bold, tx, by + (bh - font_bold.line_height) / 2,
				 r->label, strlen(r->label), ink);
		} else {
			fnt_draw(s, &font_ui, tx, by + (bh - font_ui.line_height) / 2,
				 r->label, strlen(r->label), ink);
		}
		if (r->flags & MENU_E_ARROW) {
			int ax = bx + bw - pad - 8, ay = by + bh / 2;
			for (int k = 0; k < 8; k++)
				gui_fill_rect(s, ax + k, ay - 4 + k / 2, 1, 9 - k, SM_ARROW_GREEN);
		}
		if (r->action == MENU_ALLPROGRAMS && !all_programs)
			gui_fill_rect(s, bx + pad, by - sep / 2, bw - 2 * pad, 1, SM_SEPARATOR);
		if ((r->flags & MENU_E_SEP_AFTER) && !footer)
			gui_fill_rect(s, bx + pad, by + bh + sep / 2, bw - 2 * pad, 1, SM_SEPARATOR);
	}
}

static void ctx_click(void *ctx, int cx, int cy)
{
	(void)ctx;
	(void)cx;
	if (!contextmenu_active())
		return;
	int row = (cy - CTX_PADV) / CTX_ROW;
	if (row >= 0 && row < ctx_n) {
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
	int app = item < nrows ? menu_rows[item].app : -1;
	if (action == MENU_ALLPROGRAMS) {
		all_programs = !all_programs;
		startmenu_close();
		startmenu_open();
		return;
	}
	switch (action) {
	case MENU_APP:
		if (app >= 0)
			(void)app_open_cinder(app);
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
	const int w = menu_setting("menu.width", 380);
	const int screen_h = wm_screen_height();
	const int screen_w = wm_screen_width();
	int bx = 0, by = 0, bw = 0, bh = 0;
	wm_taskbar_rect(&bx, &by, &bw, &bh);
	bool side = bw < screen_w;         /* a bar docked to the left or the right */
	int limit = screen_h - (side ? 0 : bh);
	int h = menu_natural_height(w);
	if (h > limit)
		h = limit;
	if (h < 80)
		return;
	/* The menu opens away from the edge the bar is on and stays on the screen: at the bottom it
	 * stands on the bar, at the top it hangs from it, and at a side it opens into the desktop,
	 * bottom-aligned to the bar. */
	int mx = 0, my = limit - h;
	if (side) {
		mx = (bx == 0) ? bw : bx - w;
		my = screen_h - h;
		if (mx < 0)
			mx = 0;
		if (mx + w > screen_w)
			mx = screen_w - w;
	} else if (by == 0) {
		my = bh;
	}
	int was_focused = wm_focused() ? wm_focused()->id : 0;
	struct wm_window *win = wm_open("Start", mx, my, w, h, 0, true);
	if (!win)
		return;
	wm_set_overlay(win, true);
	wm_set_overlay_dismiss(startmenu_close);
	if (was_focused)
		wm_focus_window(was_focused);
	wm_set_no_buttons(win, true);
	wm_set_chromeless(win, true);
	menu_win = win->id;
	int cx = 0, cy = 0, cw = 0, ch = 0;
	wm_content_rect(win, &cx, &cy, &cw, &ch);
	menu_place(cw, ch);
	sel = 0;
	for (unsigned i = 0; i < nrows; i++)
		if (row_shown[i]) {
			sel = (int)i;
			break;
		}
	wm_set_paint(win, menu_paint, NULL);
	wm_set_click(win, menu_click_hook, NULL);
	/* The menu sits above whatever had the focus; raising it must not take the keyboard with it,
	 * so the window that had the focus gets it back afterwards. */
	wm_raise(win->id);
	if (was_focused && wm_focused() && wm_focused()->id != was_focused)
		wm_focus_window(was_focused);
}

/* A key in the menu: the arrows move, Enter runs, Escape closes. */
/* The next row that is on screen: a hidden row is not a stop. */
static int menu_step(int from, int dir)
{
	for (int k = 1; k <= (int)nrows; k++) {
		int i = ((from + dir * k) % (int)nrows + (int)nrows) % (int)nrows;
		if (row_shown[i])
			return i;
	}
	return from;
}

bool startmenu_key(enum gui_key k)
{
	if (!startmenu_active())
		return false;
	if (k == GUI_KEY_UP) {
		sel = menu_step(sel, -1);
		return true;
	}
	if (k == GUI_KEY_DOWN) {
		sel = menu_step(sel, 1);
		return true;
	}
	if (k == GUI_KEY_ENTER) {
		menu_run((unsigned)sel);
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

/* A click inside the menu: the row whose box holds the point runs. */
void startmenu_click(int cx, int cy)
{
	if (!startmenu_active())
		return;
	for (unsigned i = 0; i < nrows; i++) {
		if (!row_shown[i])
			continue;
		const struct menu_box *b = &row_box[i];
		if (cx >= b->x && cx < b->x + b->w && cy >= b->y && cy < b->y + b->h) {
			sel = (int)i;
			menu_run(i);
			return;
		}
	}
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
