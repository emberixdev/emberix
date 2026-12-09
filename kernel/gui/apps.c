/* SPDX-License-Identifier: Apache-2.0 */
#include "glapp.h"
#include "vkapp.h"
#include <kernel.h>
#include "apps.h"
#include "mark.h"

#include <emberix/version.h>
#include "cinderapp.h"
#include "../fs/vfs.h"
#include "../core/ntver.h"
#include "../core/dll.h"
#include "../core/pe.h"
#include "theme.h"
#include "icons.h"
#include "controls.h"
#include "text.h"

static struct app table[APP_MAX];
static unsigned count;
static uint32_t img_pixels[IMG_POOL_W * IMG_POOL_H];
static struct image img_cur;

void apps_init(void)
{
	memset(table, 0, sizeof(table));
	count = 0;
	memset(&img_cur, 0, sizeof(img_cur));
}

unsigned apps_count(void)
{
	return count;
}

struct app *apps_at(unsigned i)
{
	return i < count ? &table[i] : NULL;
}

struct app *apps_find_window(int win)
{
	for (unsigned i = 0; i < count; i++)
		if (table[i].win == win)
			return &table[i];
	return NULL;
}

struct app *apps_open(enum app_kind kind)
{
	if (count >= APP_MAX) {
		/* The same rule as the window table: a fixed array that says which limit it hit. */
		kprintf("apps: no app slot left: the shell keeps %d at once; close one and try again\n",
			APP_MAX);
		return NULL;
	}
	struct app *a = &table[count++];
	memset(a, 0, sizeof(*a));
	a->kind = kind;
	a->node = -1;
	a->dir = -1;
	return a;
}

void apps_discard(struct app *a)
{
	for (unsigned i = 0; i < count; i++) {
		if (&table[i] != a)
			continue;
		for (unsigned k = i; k + 1 < count; k++)
			table[k] = table[k + 1];
		count--;
		return;
	}
}

void apps_window_closed(int win)
{
	for (unsigned i = 0; i < count; i++) {
		if (table[i].win != win)
			continue;
		for (unsigned k = i; k + 1 < count; k++)
			table[k] = table[k + 1];
		count--;
		return;
	}
}

struct image *app_image_pool(void)
{
	return &img_cur;
}

static const char *base_name(const char *path)
{
	const char *b = path;
	for (const char *p = path; *p; p++)
		if (*p == '/')
			b = p + 1;
	return b;
}

static bool ends_with(const char *s, const char *suffix)
{
	size_t n = 0, m = 0;
	while (s[n])
		n++;
	while (suffix[m])
		m++;
	if (m > n)
		return false;
	for (size_t i = 0; i < m; i++)
		if (s[n - m + i] != suffix[i])
			return false;
	return true;
}

/* ---------- dialogs ---------- */
/* A click in a dialog: OK is the button at the bottom of the window, and a click in that row
 * closes the dialog, which is what a person expects of a window with one button. */
static void dialog_click(void *ctx, int cx, int cy)
{
	struct app *a = ctx;
	struct wm_window *w = a && a->win ? wm_find(a->win) : NULL;
	if (!w)
		return;
	int cw = 0, ch = 0, x = 0, y = 0;
	wm_content_rect(w, &x, &y, &cw, &ch);
	(void)x;
	if (ch > WM_BTN_ROW && cw > 0 && cy >= ch - WM_BTN_ROW) {
		int id = a->win;
		a->win = 0;
		wm_close(id);
		apps_window_closed(id);
	}
	(void)cx;
}

struct app *app_dialog(const char *title, const char *text)
{
	struct app *a = apps_open(APP_DIALOG);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open(title, 60, WM_TOP_BAR + 40, 460, 124, 0, true);
	if (!w) {
		count--;
		return NULL;
	}
	a->win = w->id;
	wm_write_line(w, text);
	wm_set_line_icon(w, icon_image(ICON_WARNING));
	wm_set_status("Enter or the OK button closes this window");
	wm_set_click(w, dialog_click, a);
	return a;
}

struct app *app_open_info(const char *title, const char *text)
{
	struct app *a = apps_open(APP_INFO);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open(title, 90, WM_TOP_BAR + 30, 460, 220, 0, false);
	if (!w) {
		count--;
		return NULL;
	}
	a->win = w->id;
	wm_write_line(w, text);
	return a;
}


/* ---------- the about panel ---------- */
/* The mark, the version in the bitmap face and two lines about what this is. It is painted
 * rather than written into a text line, because the mark and the label are pictures. */
static void about_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	(void)ctx;
	uint32_t bg = 0xF0F2F5u;
	gui_fill_rect(s, x, y, w, h, bg);
	int plate = 96;
	int px = x + 20, py = y + 20;
	if (py + plate > y + h - 10)
		plate = y + h - 10 - py;
	if (plate < 40)
		plate = 40;
	/* the light page takes the bright-cloth colourway on a dark plate, so the white checks and
	 * the dark ember both read */
	mark_draw_badge_wave(s, px, py, plate, &mark_ink_dark, 0xF2F6FAu);
	const char *label = emberix_version_label();
	int scale = 3;
	int lw = mark_label_width(scale, label);
	int lx = px + plate + 20;
	if (lx + lw > x + w - 12)
		lx = x + w - lw - 12;
	/* the wordmark first, in its longest form that fits, then the version under it */
	mark_word(s, lx, py + 4, 3, x + w - lx - 12, 0x14202Eu, 0);
	mark_label(s, lx, py + 4 + 16 * 3 + 8, scale - 1, label, 0x2B3A48u, 0);
	int ty = py + 4 + 16 * 3 + 8 + 16 * (scale - 1) + 12;
	fnt_draw(s, &font_ui, lx, ty, "Emberix: a small system of its own.", 34, 0x2B3A48u);
	fnt_draw(s, &font_ui, lx, ty + font_ui.line_height, "FLUX " FLUX_VERSION ", Cinder and the "
		 "Ember API.", 38, 0x4A5B6Bu);
}

struct app *app_open_about(void)
{
	struct app *a = apps_open(APP_INFO);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open("About Emberix", 120, WM_TOP_BAR + 40, 480, 250, 0, false);
	if (!w) {
		count--;
		return NULL;
	}
	a->win = w->id;
	wm_set_paint(w, about_paint, NULL);
	wm_set_status("About Emberix: the mark and the version this build reports");
	return a;
}

/* ---------- the file manager ---------- */
static int child_at(int dir, unsigned index)
{
	int child = vfs_first_child(dir);
	for (unsigned i = 0; i < index && child >= 0; i++)
		child = vfs_next_sibling(child);
	return child;
}

static unsigned child_count(int dir)
{
	unsigned n = 0;
	for (int c = vfs_first_child(dir); c >= 0; c = vfs_next_sibling(c))
		n++;
	return n;
}

/* The icon a file manager row carries: folders, then the extension, else a plain page. */
static const struct image *row_icon(const struct vfs_node *n)
{
	if (n->kind == VFS_DIR)
		return icon_image(ICON_FOLDER);
	if (ends_with(n->name, ".png") || ends_with(n->name, ".bmp"))
		return icon_image(ICON_PICTURE);
	if (ends_with(n->name, ".exe"))
		return icon_image(ICON_PROGRAM);
	if (ends_with(n->name, ".dll"))
		return icon_image(ICON_LIBRARY);
	return icon_image(ICON_FILE);
}

static void files_redraw(struct app *a)
{
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return;
	char path[96];
	if (!vfs_path(a->dir, path, sizeof(path)))
		path[0] = '\0';
	wm_set_title(w, path);
	wm_clear(w);
	unsigned total = child_count(a->dir);
	if (a->sel >= total && total)
		a->sel = total - 1;
	unsigned rows = wm_visible_rows(w);
	if (a->sel < a->top)
		a->top = a->sel;
	if (rows && a->sel >= a->top + rows)
		a->top = a->sel - rows + 1;
	char line[96];
	for (unsigned r = 0; r < rows; r++) {
		unsigned idx = a->top + r;
		int c = child_at(a->dir, idx);
		if (c < 0)
			break;
		const struct vfs_node *n = vfs_node(c);
		if (!n)
			break;
		const char *mark = idx == a->sel ? ">" : " ";
		if (n->kind == VFS_DIR)
			ksnprintf(line, sizeof(line), "%s %-20s <dir>", mark, n->name);
		else
			ksnprintf(line, sizeof(line), "%s %-20s %lu", mark, n->name,
				 (unsigned long)n->size);
		wm_write_line(w, line);
		wm_set_line_icon(w, row_icon(n));
	}
	if (total == 0)
		wm_write_line(w, "  (empty)");
	wm_set_status("Files: Up/Down select, Enter open, Backspace up a folder, Tab next window");
}

struct app *app_open_files(int dir)
{
	if (dir < 0 || !vfs_is_dir(dir))
		dir = vfs_root();
	struct app *a = apps_open(APP_FILES);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open("Files", 24, WM_TOP_BAR + 12, 420, 260, 0, false);
	if (!w) {
		count--;
		return NULL;
	}
	a->win = w->id;
	a->dir = dir;
	files_redraw(a);
	return a;
}

/* ---------- the text editor ---------- */
static void editor_load(struct app *a, int node)
{
	a->node = node;
	a->nlines = 0;
	a->cursor = 0;
	a->dirty = false;
	size_t size = vfs_size(node);
	if (size == 0) {
		a->nlines = 1;
		a->text[0][0] = '\0';
		return;
	}
	unsigned line = 0, col = 0;
	uint8_t c;
	for (size_t i = 0; i < size && line < EDIT_MAX_LINES; i++) {
		if (vfs_read(node, i, &c, 1) != 1)
			break;
		if (c == '\n') {
			a->text[line][col] = '\0';
			line++;
			col = 0;
			continue;
		}
		if (c == '\r')
			continue;
		if (col < EDIT_COLS)
			a->text[line][col++] = (char)c;
	}
	if (line < EDIT_MAX_LINES) {
		a->text[line][col] = '\0';
		line++;
	}
	a->nlines = line ? line : 1;
}

static void editor_redraw(struct app *a)
{
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return;
	wm_set_title(w, a->path[0] ? base_name(a->path) : "Edit");
	wm_clear(w);
	unsigned rows = wm_visible_rows(w);
	if (!rows)
		return;
	if (a->cursor < a->top)
		a->top = a->cursor;
	if (a->cursor >= a->top + rows)
		a->top = a->cursor - rows + 1;
	char line[EDIT_COLS + 8];
	for (unsigned r = 0; r < rows; r++) {
		unsigned idx = a->top + r;
		if (idx >= a->nlines)
			break;
		ksnprintf(line, sizeof(line), "%c%s", idx == a->cursor ? '|' : ' ', a->text[idx]);
		wm_write_line(w, line);
	}
	char status[80];
	ksnprintf(status, sizeof(status), "Edit: line %u/%u%s  Enter: next line, Ctrl+S saves",
		 a->cursor + 1, a->nlines, a->dirty ? " *modified*" : "");
	wm_set_status(status);
}

struct app *app_open_editor(int node)
{
	if (node < 0)
		return NULL;
	struct app *a = apps_open(APP_EDITOR);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open("Edit", 40, WM_TOP_BAR + 16, 500, 280, 0, false);
	if (!w) {
		count--;
		return NULL;
	}
	a->win = w->id;
	vfs_path(node, a->path, sizeof(a->path));
	editor_load(a, node);
	editor_redraw(a);
	return a;
}

static bool editor_save(struct app *a)
{
	if (a->node < 0)
		return false;
	static char buf[EDIT_MAX_LINES * (EDIT_COLS + 1)];
	size_t len = 0;
	for (unsigned i = 0; i < a->nlines; i++) {
		size_t k = 0;
		while (a->text[i][k] && len + 1 < sizeof(buf))
			buf[len++] = a->text[i][k++];
		if (i + 1 < a->nlines && len + 1 < sizeof(buf))
			buf[len++] = '\n';
	}
	if (!vfs_set_contents(a->node, buf, len))
		return false;
	a->dirty = false;
	return true;
}

/* ---------- the image viewer ---------- */
/* The viewer decodes from one buffer. This is the viewer's own limit, not the file system's:
 * a writable file can now be megabytes, and the decoder still wants the whole image at once. */
#define VIEWER_MAX_BYTES (64 * 1024)

struct app *app_open_viewer(int node)
{
	if (node < 0)
		return NULL;
	static uint8_t bytes[VIEWER_MAX_BYTES];
	size_t size = vfs_size(node);
	if (size == 0 || size > sizeof(bytes))
		return app_dialog("Image", "That image is larger than this build's viewer holds.");
	size_t got = vfs_read(node, 0, bytes, size);
	if (got != size)
		return app_dialog("Image", "The file could not be read.");
	struct image *img = app_image_pool();
	enum img_err e = img_decode(bytes, got, img, img_pixels, IMG_POOL_W * IMG_POOL_H);
	if (e != IMG_OK) {
		char msg[96];
		ksnprintf(msg, sizeof(msg), "%s: %s", img_err_str(e),
			 img_format_name(img_detect(bytes, got)));
		return app_dialog("Image", msg);
	}
	struct app *a = apps_open(APP_VIEWER);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open("View", 70, WM_TOP_BAR + 20, 360, 300, 0, false);
	if (!w) {
		count--;
		return NULL;
	}
	a->win = w->id;
	a->node = node;
	vfs_path(node, a->path, sizeof(a->path));
	wm_set_image(w, img);
	char line[96];
	ksnprintf(line, sizeof(line), "%s %dx%d", img_format_name(img_detect(bytes, got)), img->w,
		 img->h);
	wm_write_line(w, line);
	wm_set_status("View: Esc closes the window, Tab moves to the next window");
	return a;
}

/* ---------- settings: a real control panel ---------- */

/*
 * The settings window is drawn from the control library rather than from text lines: a heading,
 * three group boxes (the theme, the Windows version the personality reports, and the two effects),
 * a text field for the start button's name, and two buttons. The window has no text lines at all,
 * so the whole face comes from settings_paint(), which the window manager calls every frame with
 * the content rectangle.
 *
 * The layout lives in one function, set_layout(), and both the drawing and the click handling go
 * through it, so a click can never land on a control other than the one drawn there.
 */
#define SET_HOVER_NONE  (-1)
#define SET_HOVER_GLASS 200
#define SET_HOVER_ANIM  201
#define SET_HOVER_FIELD 202
#define SET_HOVER_DEF   203
#define SET_HOVER_OK    204
#define SET_VER_BASE    100

static struct {
	unsigned ver;               /* the version row selected */
	int hover;                  /* which control the pointer is over, or SET_HOVER_NONE */
	bool focus_name;            /* the start button's field has the keyboard */
	char name[24];
	unsigned name_len;
	int caret;
} set;

struct set_layout {
	int hx, hy;
	int th_x, th_y, th_w, th_h;
	int vr_x, vr_y, vr_w, vr_h;
	int fx_x, fx_y, fx_w, fx_h;
	int label_x, field_x, field_y, field_w, field_h;
	int ok_x, ok_y, ok_w, ok_h;
	int def_x, def_y, def_w, def_h;
};

static void set_layout(int x, int y, int w, int h, struct set_layout *L)
{
	(void)h;
	int pad = 14;
	int gw = w - 2 * pad;
	L->hx = x + pad;
	L->hy = y + 8;
	int cy = y + 8 + ui_heading_height() + 8;
	L->th_x = x + pad;
	L->th_y = cy;
	L->th_w = gw;
	L->th_h = 18 + (int)theme_count() * UI_ROW_H;
	cy += L->th_h + 8;
	L->vr_x = x + pad;
	L->vr_y = cy;
	L->vr_w = gw;
	L->vr_h = 18 + (int)ntv_count() * UI_ROW_H;
	cy += L->vr_h + 8;
	L->fx_x = x + pad;
	L->fx_y = cy;
	L->fx_w = gw;
	L->fx_h = 18 + 2 * UI_ROW_H;
	cy += L->fx_h + 10;
	L->label_x = x + pad;
	L->field_y = cy;
	L->field_x = x + pad + 96;
	L->field_w = gw - 96;
	L->field_h = ui_textfield_height();
	cy += L->field_h + 12;
	int bw = 92, bh = ui_button_height();
	L->ok_w = bw;
	L->ok_h = bh;
	L->ok_x = x + w - pad - bw;
	L->ok_y = cy;
	L->def_x = L->ok_x - bw - 8;
	L->def_y = cy;
	L->def_w = bw;
	L->def_h = bh;
}

/* Which theme row is under a point, or -1. */
static int set_theme_at(const struct set_layout *L, int px, int py)
{
	for (unsigned i = 0; i < theme_count(); i++) {
		int ry = L->th_y + 14 + (int)i * UI_ROW_H;
		if (px >= L->th_x + 8 && px < L->th_x + L->th_w - 8 && py >= ry &&
		    py < ry + UI_ROW_H)
			return (int)i;
	}
	return -1;
}

static int set_version_at(const struct set_layout *L, int px, int py)
{
	for (unsigned i = 0; i < ntv_count(); i++) {
		int ry = L->vr_y + 14 + (int)i * UI_ROW_H;
		if (px >= L->vr_x + 8 && px < L->vr_x + L->vr_w - 8 && py >= ry && py < ry + UI_ROW_H)
			return (int)i;
	}
	return -1;
}

static bool set_in(int px, int py, int x, int y, int w, int h)
{
	return px >= x && px < x + w && py >= y && py < y + h;
}

static void settings_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	(void)ctx;
	struct set_layout L;
	set_layout(x, y, w, h, &L);
	/* The panel's page is light, the way Windows' own settings pages are: Luna's control colours
	 * are made for a light window, and dark text on a dark window is no text at all. */
	uint32_t bg = 0xF0F2F5u;
	gui_fill_rect(s, x, y, w, h, bg);
	ui_heading(s, L.hx, L.hy, "Appearance");
	ui_groupbox(s, L.th_x, L.th_y, L.th_w, L.th_h, "Theme", bg);
	for (unsigned i = 0; i < theme_count(); i++)
		ui_radio(s, L.th_x + 10, L.th_y + 14 + (int)i * UI_ROW_H, theme_at(i)->name,
			 i == theme_current_index(), set.hover == (int)i);
	ui_groupbox(s, L.vr_x, L.vr_y, L.vr_w, L.vr_h, "Windows version", bg);
	for (unsigned i = 0; i < ntv_count(); i++)
		ui_radio(s, L.vr_x + 10, L.vr_y + 14 + (int)i * UI_ROW_H, ntv_all()[i].name,
			 i == set.ver, set.hover == SET_VER_BASE + (int)i);
	ui_groupbox(s, L.fx_x, L.fx_y, L.fx_w, L.fx_h, "Effects", bg);
	ui_checkbox(s, L.fx_x + 10, L.fx_y + 14, "Aero glass", wm_glass(),
		    set.hover == SET_HOVER_GLASS);
	ui_checkbox(s, L.fx_x + 10, L.fx_y + 14 + UI_ROW_H, "Window animations", wm_animations(),
		    set.hover == SET_HOVER_ANIM);
	fnt_draw(s, &font_ui, L.label_x, L.field_y + (UI_ROW_H - font_ui.line_height) / 2,
		 "Start button", 12, 0x1A1E24u);
	ui_textfield(s, L.field_x, L.field_y, L.field_w, L.field_h, set.name, set.name_len,
		     set.focus_name ? set.caret : -1, set.focus_name);
	ui_button(s, L.def_x, L.def_y, L.def_w, L.def_h, "Defaults",
		  set.hover == SET_HOVER_DEF ? UI_BTN_HOVER : UI_BTN_NORMAL);
	ui_button(s, L.ok_x, L.ok_y, L.ok_w, L.ok_h, "OK",
		  set.hover == SET_HOVER_OK ? UI_BTN_HOVER : UI_BTN_NORMAL);
}

/* Apply the start button's name: the taskbar's start orb label is the one thing in this window
 * that changes something outside it. */
static void settings_apply_name(void)
{
	set.name[set.name_len] = '\0';
	if (set.name_len)
		wm_set_start(set.name, icon_image(ICON_MARK));
	set.focus_name = false;
	set.caret = (int)set.name_len;
}

static void settings_click(void *ctx, int cx, int cy)
{
	struct app *a = ctx;
	if (!a)
		return;
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return;
	int x, y, cw, ch;
	wm_content_rect(w, &x, &y, &cw, &ch);
	struct set_layout L;
	set_layout(x, y, cw, ch, &L);
	int px = x + cx, py = y + cy;
	int ti = set_theme_at(&L, px, py);
	if (ti >= 0) {
		(void)theme_select((unsigned)ti);
		wm_set_status("Settings: theme changed");
		return;
	}
	int vi = set_version_at(&L, px, py);
	if (vi >= 0) {
		set.ver = (unsigned)vi;
		(void)ntv_select(set.ver);
		wm_set_status("Settings: the version programs see has changed");
		return;
	}
	if (set_in(px, py, L.fx_x + 10, L.fx_y + 14, 200, UI_ROW_H)) {
		wm_set_glass(!wm_glass());
		wm_set_status(wm_glass() ? "Settings: glass on" : "Settings: glass off");
		return;
	}
	if (set_in(px, py, L.fx_x + 10, L.fx_y + 14 + UI_ROW_H, 220, UI_ROW_H)) {
		wm_set_animations(!wm_animations());
		return;
	}
	if (set_in(px, py, L.field_x, L.field_y, L.field_w, L.field_h)) {
		set.focus_name = true;
		set.caret = (int)set.name_len;
		return;
	}
	if (set_in(px, py, L.def_x, L.def_y, L.def_w, L.def_h)) {
		(void)theme_select(0);
		wm_set_glass(true);
		wm_set_animations(true);
		wm_set_status("Settings: back to the defaults");
		return;
	}
	if (set_in(px, py, L.ok_x, L.ok_y, L.ok_w, L.ok_h)) {
		settings_apply_name();
		wm_close(w->id);
		return;
	}
	/* a click anywhere else takes the keyboard out of the name field */
	settings_apply_name();
}

struct app *app_open_settings(void)
{
	struct app *a = apps_open(APP_SETTINGS);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open("Appearance", 60, WM_TOP_BAR + 24, 520, 430, 0, false);
	if (!w) {
		count--;
		return NULL;
	}
	a->win = w->id;
	a->sel = ntv_current_index();
	set.ver = ntv_current_index();
	set.hover = SET_HOVER_NONE;
	set.focus_name = false;
	if (!set.name[0]) {
		const char *n = "Hearth";
		unsigned i = 0;
		while (n[i] && i < sizeof(set.name) - 1) {
			set.name[i] = n[i];
			i++;
		}
		set.name[i] = '\0';
		set.name_len = i;
	}
	set.caret = (int)set.name_len;
	wm_set_window_icon(w, icon_image(ICON_MARK));
	wm_set_paint(w, settings_paint, NULL);
	/* the page is light, so the pad around it must be too */
	wm_set_client_bg(w, 0xF0F2F5u);
	wm_set_click(w, settings_click, a);
	wm_set_status("Settings: click a theme, a version or an effect; OK closes");
	return a;
}

unsigned settings_version_index(void)
{
	return set.ver;
}

/* ---------- the games ---------- */

/* The board is not text, so the window asks for it: this is called every frame with the
 * content rectangle, and the status line the app wrote stays on top of it. */
static void game_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	struct app *a = ctx;
	if (!a || a->kind != APP_GAME)
		return;
	int top = WM_LINE_H + 2;
	if (h - top < 8)
		top = 0;
	game_render(s, &a->game, x, y + top, w, h - top, theme_current());
}

static void game_redraw(struct app *a);

/* A click in the board. The content rectangle is asked for again rather than remembered, so a
 * resized or moved window still hit-tests where it is now. */
static void game_clicked(void *ctx, int cx, int cy)
{
	struct app *a = ctx;
	if (!a || a->kind != APP_GAME)
		return;
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return;
	int x = 0, y = 0, cw = 0, ch = 0;
	wm_content_rect(w, &x, &y, &cw, &ch);
	(void)x;
	(void)y;
	int top = WM_LINE_H + 2;
	if (ch - top < 8)
		top = 0;
	if (game_click(&a->game, cx, cy - top, cw, ch - top, false))
		game_redraw(a);
}

static void game_redraw(struct app *a)
{
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return;
	char buf[96];
	wm_clear(w);
	wm_write_line(w, game_status(&a->game, buf, sizeof(buf)));
	wm_end_line(w);
}

struct app *app_open_game(enum game_kind kind)
{
	if (kind < 0 || kind >= GAME_COUNT)
		return NULL;
	struct app *a = apps_open(APP_GAME);
	if (!a)
		return NULL;
	int w = 268, h = 306;
	if (kind == GAME_SNAKE) {
		w = 372;
		h = 300;
	} else if (kind == GAME_LIGHTS) {
		w = 252;
		h = 250;
	}
	struct wm_window *win = wm_open(game_name(kind), 40, WM_TOP_BAR + 24, w, h, 0, false);
	if (!win) {
		count--;
		return NULL;
	}
	a->win = win->id;
	game_start(&a->game, kind, 0x5EEDu + (uint32_t)kind * 7919u);
	wm_set_paint(win, game_paint, a);
	wm_set_click(win, game_clicked, a);
	game_redraw(a);
	return a;
}

/* ---------- opening whatever a path is ---------- */
struct app *app_open_path(int node)
{
	if (node < 0)
		return app_dialog("Error", "No such file or folder.");
	const struct vfs_node *n = vfs_node(node);
	if (!n)
		return app_dialog("Error", "No such file or folder.");
	if (n->kind == VFS_DIR)
		return app_open_files(node);

	char path[96];
	vfs_path(node, path, sizeof(path));
	if (ends_with(n->name, ".txt") || ends_with(n->name, ".md") || ends_with(n->name, ".lua") ||
	    ends_with(n->name, ".c") || ends_with(n->name, ".h"))
		return app_open_editor(node);
	if (ends_with(n->name, ".cin"))
		return app_open_cinder(node);
	if (ends_with(n->name, ".bmp") || ends_with(n->name, ".png"))
		return app_open_viewer(node);
	if (ends_with(n->name, ".dll")) {
		struct dll_registry *reg = dll_global();
		struct dll_module *m = reg ? dll_find(reg, n->name, strlen(n->name)) : NULL;
		static char text[1024];
		if (m) {
			int off = ksnprintf(text, sizeof(text), "%s: a system library, %u exports\n",
					   m->name, dll_export_count(m));
			for (uint32_t k = 0; k <= m->api.mask && off > 0 && off < (int)sizeof(text) - 40;
			     k++) {
				const struct flxm_entry *e = &m->api.tab[k];
				if (!e->name_len)
					continue;
				const char *act = apimap_action_name((enum apimap_action)e->action);
				char name[32];
				size_t nl = e->name_len < sizeof(name) - 1 ? e->name_len : sizeof(name) - 1;
				memcpy(name, m->api.str + e->name_off, nl);
				name[nl] = '\0';
				off += ksnprintf(text + off, sizeof(text) - (size_t)off, "  %-24s %s\n", name,
						act);
			}
			return app_open_info(path, text);
		}
		return app_open_info(path, "Not a system library this build has. Native libraries "
					   "are loaded from a program's own folder.");
	}
	if (ends_with(n->name, ".exe")) {
		static uint8_t bytes[8192];
		size_t size = vfs_size(node);
		if (size == 0 || size > sizeof(bytes))
			return app_dialog("Program", "That file is too large for this build.");
		size_t got = vfs_read(node, 0, bytes, size);
		struct pe_image img;
		enum pe_err pe = pe_parse(&img, bytes, got);
		static char text[512];
		if (pe != PE_OK) {
			ksnprintf(text, sizeof(text), "%s: %s", path, pe_err_str(pe));
			return app_dialog("Program", text);
		}
		ksnprintf(text, sizeof(text),
			 "%s\n%s image, %u sections, %u exports\nbase %#llx, entry %#x, image %#x\n"
			 "Running a Windows program is the next layer; this build reads it and says so.",
			 path, img.dll ? "a DLL" : "an executable", img.section_count,
			 pe_export_count(&img), (unsigned long long)img.image_base, img.entry_rva,
			 img.image_size);
		return app_open_info(path, text);
	}
	return app_open_info(path, "This build has no application for that kind of file.");
}

/* ---------- keys ---------- */
bool app_key(struct app *a, char c)
{
	if (!a)
		return false;
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return false;
	if (a->kind == APP_SETTINGS && set.focus_name) {
		if (c >= 0x20 && c < 0x7F && set.name_len + 1 < sizeof(set.name)) {
			set.name[set.name_len++] = c;
			set.name[set.name_len] = '\0';
			set.caret = (int)set.name_len;
			return true;
		}
		return false;
	}
	if (a->kind == APP_GAME) {
		if (c == 0)
			return false;
		game_key(&a->game, c);
		game_redraw(a);
		return true;
	}
	if (a->kind == APP_GL)
		return glapp_key(a, c);
	if (a->kind == APP_VK)
		return vkapp_key(a, c);
	if (a->kind == APP_CINDER && a->graphic) {
		if (c == 0)
			return false;
		a->pending_key = c == '\r' ? EK_ENTER : (unsigned char)c;
		cinderapp_redraw(a);
		return true;
	}
	if (a->kind == APP_EDITOR) {
		unsigned len = 0;
		while (a->text[a->cursor][len])
			len++;
		if (c == 19) {                       /* Ctrl+S */
			if (editor_save(a))
				wm_set_status("Edit: saved");
			else
				wm_set_status("Edit: this file cannot be written");
			editor_redraw(a);
			return true;
		}
		if (len < EDIT_COLS && c >= 32) {
			a->text[a->cursor][len] = c;
			a->text[a->cursor][len + 1] = '\0';
			a->dirty = true;
			editor_redraw(a);
			return true;
		}
	}
	return false;
}

bool app_special(struct app *a, enum gui_key k)
{
	if (!a)
		return false;
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return false;
	if (a->kind == APP_CINDER)
		return cinderapp_special(a, k);
	if (a->kind == APP_GL)
		return glapp_special(a, k);
	if (a->kind == APP_VK)
		return vkapp_special(a, k);
	switch (a->kind) {
	case APP_GAME: {
		char k2 = 0;
		if (k == GUI_KEY_UP)
			k2 = 'w';
		else if (k == GUI_KEY_DOWN)
			k2 = 's';
		else if (k == GUI_KEY_LEFT)
			k2 = 'a';
		else if (k == GUI_KEY_RIGHT)
			k2 = 'd';
		else if (k == GUI_KEY_ENTER)
			k2 = ' ';
		if (!k2)
			return false;
		game_key(&a->game, k2);
		game_redraw(a);
		return true;
	}
	case APP_DIALOG:
		if (k == GUI_KEY_ENTER || k == GUI_KEY_ESC) {
			wm_close(a->win);
			return true;
		}
		return false;
	case APP_FILES: {
		unsigned total = child_count(a->dir);
		if (k == GUI_KEY_DOWN && a->sel + 1 < total) {
			a->sel++;
			files_redraw(a);
			return true;
		}
		if (k == GUI_KEY_UP && a->sel > 0) {
			a->sel--;
			files_redraw(a);
			return true;
		}
		if (k == GUI_KEY_BACKSPACE) {
			int parent = vfs_parent(a->dir);
			if (parent >= 0) {
				a->dir = parent;
				a->sel = 0;
				a->top = 0;
				files_redraw(a);
			}
			return true;
		}
		if (k == GUI_KEY_ENTER) {
			int c = child_at(a->dir, a->sel);
			if (c >= 0) {
				if (vfs_is_dir(c)) {
					a->dir = c;
					a->sel = 0;
					a->top = 0;
					files_redraw(a);
				} else {
					app_open_path(c);
				}
			}
			return true;
		}
		return false;
	}
	case APP_EDITOR:
		if (k == GUI_KEY_DOWN && a->cursor + 1 < a->nlines) {
			a->cursor++;
			editor_redraw(a);
			return true;
		}
		if (k == GUI_KEY_UP && a->cursor > 0) {
			a->cursor--;
			editor_redraw(a);
			return true;
		}
		if (k == GUI_KEY_BACKSPACE) {
			unsigned len = 0;
			while (a->text[a->cursor][len])
				len++;
			if (len > 0) {
				a->text[a->cursor][len - 1] = '\0';
				a->dirty = true;
				editor_redraw(a);
			}
			return true;
		}
		if (k == GUI_KEY_ENTER) {
			/* commit this line, then start the next one */
			bool saved = editor_save(a);
			if (a->nlines < EDIT_MAX_LINES) {
				a->nlines++;
				a->text[a->nlines - 1][0] = '\0';
			}
			a->cursor = a->cursor + 1 < a->nlines ? a->cursor + 1 : a->nlines - 1;
			if (!saved)
				wm_set_status("Edit: this file cannot be written");
			editor_redraw(a);
			return true;
		}
		return false;
	case APP_SETTINGS:
		if (set.focus_name) {
			if (k == GUI_KEY_BACKSPACE) {
				if (set.name_len) {
					set.name_len--;
					set.name[set.name_len] = '\0';
					set.caret = (int)set.name_len;
				}
				return true;
			}
			if (k == GUI_KEY_ENTER) {
				settings_apply_name();
				return true;
			}
			if (k == GUI_KEY_ESC) {
				set.focus_name = false;
				return true;
			}
			return false;
		}
		if (k == GUI_KEY_DOWN && set.ver + 1 < ntv_count()) {
			set.ver++;
			a->sel = set.ver;
			return true;
		}
		if (k == GUI_KEY_UP && set.ver > 0) {
			set.ver--;
			a->sel = set.ver;
			return true;
		}
		if (k == GUI_KEY_ENTER) {
			(void)ntv_select(set.ver);
			wm_set_status("Settings: the version programs see has changed");
			return true;
		}
		if (k == GUI_KEY_RIGHT || k == GUI_KEY_LEFT) {
			unsigned n = theme_count();
			unsigned i = theme_current_index();
			i = k == GUI_KEY_RIGHT ? (i + 1) % n : (i + n - 1) % n;
			(void)theme_select(i);
			wm_set_status("Settings: theme changed");
			return true;
		}
		if (k == GUI_KEY_ESC) {
			settings_apply_name();
			wm_close(a->win);
			return true;
		}
		return false;
	case APP_VIEWER:
		if (k == GUI_KEY_ESC) {
			wm_close(a->win);
			return true;
		}
		return false;
	default:
		return false;
	}
}

void app_redraw(struct app *a)
{
	if (!a)
		return;
	switch (a->kind) {
	case APP_FILES: files_redraw(a); break;
	case APP_EDITOR: editor_redraw(a); break;
	case APP_SETTINGS: break;   /* the window paints its own controls */
	case APP_GAME: game_redraw(a); break;
	case APP_CINDER: cinderapp_redraw(a); break;
	case APP_GL: glapp_redraw(a); break;
	case APP_VK: vkapp_redraw(a); break;
	default: break;
	}
}
