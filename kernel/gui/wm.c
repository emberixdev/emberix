/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "wm.h"
#include "theme.h"
#include "mark.h"

#include <emberix/version.h>

#include "text.h"

static uint32_t ramp_row(const uint32_t *r, unsigned n, int gy, int h, uint32_t top,
			 uint32_t bot);

/* How round the corners are: windows and the taskbar, then buttons. */
#define WM_RADIUS_WIN 6
#define WM_RADIUS_BTN 4
/* How long a window takes to open or close, in milliseconds. Short enough to feel like a
 * response rather than an effect, long enough to be seen under slow emulation. */
#define WM_ANIM_MS 150

/* The sidebar down the right edge: the clock, the status line and the system line. It is where
 * the status text lives, so a long hint can no longer run into the clock on the taskbar. */
#define WM_SIDEBAR_W 168
#define WM_SIDEBAR_MIN_SCREEN 640

static struct wm_window windows[WM_MAX_WINDOWS];   /* index order is the z-order */
static unsigned count;
static struct wm_window raise_scratch;   /* one window moved during a raise */
static int next_id = 1;
static int screen_w, screen_h;
static int focus = -1;                             /* index into windows */
static int tb_h = WM_TASKBAR_H;   /* this frame's bar height: a proportion of the screen */

/* The bar's geometry as data, the way the start menu keeps its own: which edge it is docked to,
 * how thick it is, and whether it can be moved. The drawing and the hit tests both read this, so
 * a dock change moves everything on the bar together instead of leaving a button behind. The
 * thickness is the same number tb_h carries, in screen pixels. */
enum tb_dock { TB_DOCK_BOTTOM, TB_DOCK_TOP, TB_DOCK_LEFT, TB_DOCK_RIGHT };
struct tb_layout {
	unsigned dock;
	int thickness;
	bool locked;
};
static struct tb_layout tb = { TB_DOCK_LEFT, WM_TASKBAR_H, true };

/* Where the bar sits on a screen of w by h. Every other rect on the bar is measured from this. */
static void tb_rect(int w, int h, int *bx, int *by, int *bw, int *bh)
{
	int t = tb.thickness > 0 ? tb.thickness : WM_TASKBAR_H;
	switch (tb.dock) {
	case TB_DOCK_TOP:
		*bx = 0; *by = 0; *bw = w; *bh = t;
		break;
	case TB_DOCK_LEFT:
		*bx = 0; *by = 0; *bw = t; *bh = h;
		break;
	case TB_DOCK_RIGHT:
		*bx = w - t; *by = 0; *bw = t; *bh = h;
		break;
	default:
		*bx = 0; *by = h - t; *bw = w; *bh = t;
		break;
	}
}


/* One unit of the target's bar: its bar is 29 px and everything on it is measured in those
 * pixels - the start button 96 of them wide, a task button 21 high sitting 4 up from the bottom,
 * 3 between buttons. At 800x600 the unit is 1 and the numbers are the target's exactly; on a
 * bigger screen everything grows together instead of the bar growing alone. */
static int uu(int n)
{
	return (tb_h * n + 14) / 29;
}

/* The notification area: one row of icons, added and removed at runtime by whoever wants one. The
 * array is compacted on removal, so the tray's width is a count and never a high-water mark. */
struct tray_icon {
	const struct image *icon;
	const char *tip;
	int id;
	bool live;
};
static struct tray_icon tray[WM_TRAY_MAX];
static int tray_next_id = 1;

static int tray_icon_w(void)
{
	return uu(16);
}

int wm_tray_add(const struct image *icon, const char *tip)
{
	for (unsigned i = 0; i < WM_TRAY_MAX; i++) {
		if (tray[i].live)
			continue;
		tray[i].live = true;
		tray[i].icon = icon;
		tray[i].tip = tip;
		tray[i].id = tray_next_id++;
		return tray[i].id;
	}
	return 0;                     /* full: the caller is told, not given a silent zero-width */
}

bool wm_tray_remove(int id)
{
	if (id <= 0)
		return false;
	unsigned i = 0;
	for (; i < WM_TRAY_MAX; i++)
		if (tray[i].live && tray[i].id == id)
			break;
	if (i == WM_TRAY_MAX)
		return false;
	tray[i].live = false;
	/* close the gap: every icon after this one moves up, so the tray is as wide as what it holds */
	for (unsigned k = i; k + 1 < WM_TRAY_MAX; k++)
		tray[k] = tray[k + 1];
	memset(&tray[WM_TRAY_MAX - 1], 0, sizeof tray[0]);
	return true;
}

unsigned wm_tray_count(void)
{
	unsigned n = 0;
	for (unsigned i = 0; i < WM_TRAY_MAX; i++)
		if (tray[i].live)
			n++;
	return n;
}

int wm_tray_width(void)
{
	unsigned n = wm_tray_count();
	if (!n)
		return 0;
	return (int)n * tray_icon_w() + (int)(n - 1) * uu(2) + 2 * uu(4);
}
static void (*overlay_dismiss)(void);               /* the shell's menu-dismiss hook */
static char status_text[80];
static char banner[80];
static char key_debug[24];
static char perf_text[24];
static char mods_text[32];
static const struct image *wallpaper;
static const struct image *start_icon;
static const struct image *title_icon;
static char start_label[24];
#define START_FLAG 16   /* the mark's box on the start button */
static char clock_text[24];

/* Glass and animation state. Both are settings, so they are switched by the desktop and the
 * shell rather than compiled in; wm_init() puts them back to off so a test starts from the
 * classic frame with nothing moving. */
static bool glass_on;
/* Which window and which caption button the pointer is over, for the hover state: -1 for none.
 * wm_mouse_move() keeps it up to date and the renderer reads it. */
static int cap_hover_win;
static int cap_hover_idx = -1;
/* The pointer, read by the taskbar's hover state as well as by the cursor drawing. */
static int cur_x, cur_y;
static bool cur_on;
static bool anim_on;
static uint64_t now_ms;

/* The cached wallpaper for the glass: a copy a third of the screen's size, and a blurred copy of
 * it. Two copies, because a window's rounded corner has to show the wallpaper sharp: the frame is
 * glass, the corner cut is not. */
#define GLASS_MAX_W 512
#define GLASS_MAX_H 384
#define GLASS_DIV   3
static struct surface glass_blur, glass_sharp;
static uint32_t glass_blur_px[GLASS_MAX_W * GLASS_MAX_H];
static uint32_t glass_sharp_px[GLASS_MAX_W * GLASS_MAX_H];
static uint32_t glass_scratch[GLASS_MAX_W];
static struct image glass_blur_img, glass_sharp_img;
static bool glass_ready;
static const struct image *glass_from;
static int glass_screen_w, glass_screen_h;   /* the screen the cache was built for */

/* defined with the rest of the animation code, below the window list it works on */
static void anim_open(struct wm_window *w, uint64_t ms);

static unsigned rows_of(int h, bool dialog, bool no_buttons)
{
	int usable = h - WM_TITLE_H - 2 * WM_BORDER - 2 * WM_PAD -
		     ((dialog && !no_buttons) ? WM_BTN_ROW : 0);
	if (usable < WM_LINE_H)
		return 0;
	unsigned rows = (unsigned)(usable / WM_LINE_H);
	/* a window taller than the line buffer has rows, but there is nothing to put in them:
	 * clamping here keeps "visible rows" a property of the buffer, not of the screen */
	return rows > WM_MAX_LINES ? WM_MAX_LINES : rows;
}

static unsigned cols_of(int w)
{
	int usable = w - 2 * WM_BORDER - 2 * WM_PAD;
	if (usable < GUI_FONT_W)
		return 0;
	unsigned c = (unsigned)(usable / GUI_FONT_W);
	return c > WM_MAX_COLS ? WM_MAX_COLS : c;
}

void wm_init(int w, int h)
{
	memset(windows, 0, sizeof(windows));
	count = 0;
	next_id = 1;
	focus = -1;
	glass_on = false;
	anim_on = false;
	now_ms = 0;
	glass_ready = false;
	glass_from = NULL;
	screen_w = w;
	screen_h = h;
	/* the bar starts where the desktop expects it: on the bottom edge, at the target's own
	 * height for this screen, and locked */
	tb.dock = TB_DOCK_BOTTOM;
	tb.locked = true;
	tb.thickness = wm_taskbar_height();
	status_text[0] = '\0';
	banner[0] = '\0';
}

int wm_screen_width(void)
{
	return screen_w;
}

int wm_screen_height(void)
{
	return screen_h;
}

unsigned wm_count(void)
{
	return count;
}

struct wm_window *wm_at(unsigned z)
{
	return z < count ? &windows[z] : NULL;
}

struct wm_window *wm_focused(void)
{
	if (focus < 0 || (unsigned)focus >= count)
		return NULL;
	return &windows[focus];
}

static void scroll_to_end(struct wm_window *w)
{
	unsigned rows = wm_visible_rows(w);
	if (w->lines > rows)
		w->first = w->lines - rows;
	else
		w->first = 0;
}

struct wm_window *wm_open(const char *title, int x, int y, int w, int h, uint32_t owner,
			  bool dialog)
{
	if (count >= WM_MAX_WINDOWS) {
		/* A fixed table, on purpose: this system's point is memory it can account for, so the
		 * answer to a full table is to say so, not to grow the array. */
		kprintf("wm: no window left: the window manager keeps %d at once; close one and try again\n",
			WM_MAX_WINDOWS);
		return NULL;
	}
	/* the smallest window that can hold a title and one line of text */
	if (w < 3 * GUI_FONT_W + 2 * WM_PAD + 2 * WM_BORDER)
		w = 3 * GUI_FONT_W + 2 * WM_PAD + 2 * WM_BORDER;
	if (h < WM_TITLE_H + WM_LINE_H + 2 * WM_PAD + 2 * WM_BORDER)
		h = WM_TITLE_H + WM_LINE_H + 2 * WM_PAD + 2 * WM_BORDER;
	/* the work area is the screen without the sidebar, so a new window never opens under it */
	int ax = 0, ay = 0, aw = 0, ah = 0;
	wm_work_area(&ax, &ay, &aw, &ah);
	int work_w = aw - (wm_sidebar_width() ? WM_SIDEBAR_W + 8 : 0);
	if (work_w < 160)
		work_w = aw;
	if (w > work_w)
		w = work_w;
	int top = ay + WM_TOP_BAR;
	if (h > ah - WM_TOP_BAR)
		h = ah - WM_TOP_BAR;

	/* a window that would leave the work area is pulled back inside it */
	if (x < ax)
		x = ax;
	if (y < top)
		y = top;
	if (x + w > work_w)
		x = work_w - w > ax ? work_w - w : ax;
	if (y + h > ay + ah)
		y = ay + ah - h > top ? ay + ah - h : top;

	struct wm_window *win = &windows[count];
	memset(win, 0, sizeof(*win));
	win->used = true;
	win->id = next_id++;
	win->owner = owner;
	win->x = x;
	win->y = y;
	win->w = w;
	win->h = h;
	win->dialog = dialog;
	wm_set_title(win, title ? title : "");
	win->lines = 1;
	focus = (int)count;
	count++;
	win->ax = x;
	win->ay = y;
	win->aw = w;
	win->ah = h;
	if (anim_on)
		anim_open(win, now_ms);
	return win;
}

/* Scroll a window's text by `delta` lines: negative is up, positive is down. The first line
 * shown is kept inside what the window holds, so a window cannot be scrolled past its text. */
void wm_scroll(struct wm_window *w, int delta)
{
	if (!w)
		return;
	unsigned rows = wm_visible_rows(w);
	unsigned most = w->lines > rows ? w->lines - rows : 0;
	int first = (int)w->first + delta;
	if (first < 0)
		first = 0;
	if ((unsigned)first > most)
		first = (int)most;
	w->first = (unsigned)first;
}

bool wm_scrollbar_rect(const struct wm_window *w, int *x, int *y, int *bw, int *bh)
{
	if (!w)
		return false;
	unsigned rows = wm_visible_rows(w);
	if (w->lines <= rows)
		return false;                    /* nothing to scroll: no bar, no dead strip */
	int cx, cy, cw, ch;
	wm_content_rect(w, &cx, &cy, &cw, &ch);
	if (cw < 4 * WM_SCROLL_W || ch < 3 * WM_SCROLL_W)
		return false;                    /* too small to draw one that can be hit */
	if (x)
		*x = cx + cw - WM_SCROLL_W;
	if (y)
		*y = cy;
	if (bw)
		*bw = WM_SCROLL_W;
	if (bh)
		*bh = ch;
	return true;
}

void wm_scroll_to(struct wm_window *w, unsigned first)
{
	if (!w)
		return;
	unsigned rows = wm_visible_rows(w);
	unsigned most = w->lines > rows ? w->lines - rows : 0;
	w->first = first > most ? most : first;
}

static bool inside(int px, int py, int x, int y, int w, int h);

/* A press on the bar. The arrows step one line, the track pages, and the thumb - anywhere the
 * press lands in the track - jumps so that place is at the top of the window. */
static bool scrollbar_click(struct wm_window *w, int x, int y)
{
	int bx = 0, by = 0, bw = 0, bh = 0;
	if (!wm_scrollbar_rect(w, &bx, &by, &bw, &bh))
		return false;
	if (!inside(x, y, bx, by, bw, bh))
		return false;
	unsigned rows = wm_visible_rows(w);
	unsigned most = w->lines > rows ? w->lines - rows : 0;
	if (y < by + WM_SCROLL_W) {
		wm_scroll(w, -1);
		return true;
	}
	if (y >= by + bh - WM_SCROLL_W) {
		wm_scroll(w, 1);
		return true;
	}
	int track = bh - 2 * WM_SCROLL_W;
	if (track <= 0 || most == 0)
		return true;
	int pos = y - (by + WM_SCROLL_W);
	if (pos < 0)
		pos = 0;
	unsigned first = (unsigned)(((long)pos * (long)most) / track);
	wm_scroll_to(w, first);
	return true;
}

/* True when the window is showing text older than its last line: what the scroll marker says. */
bool wm_scrolled(const struct wm_window *w)
{
	if (!w)
		return false;
	unsigned rows = wm_visible_rows(w);
	unsigned most = w->lines > rows ? w->lines - rows : 0;
	return w->first < most;
}

void wm_scroll_end(struct wm_window *w)
{
	if (w)
		scroll_to_end(w);
}

void wm_set_click(struct wm_window *w, void (*fn)(void *ctx, int cx, int cy), void *ctx)
{
	if (!w)
		return;
	w->click = fn;
	w->click_ctx = ctx;
}

void wm_set_image(struct wm_window *w, const struct image *img)
{
	if (w)
		w->image = img;
}

void wm_toggle_maximize(struct wm_window *w)
{
	if (!w)
		return;
	if (!w->maximized) {
		w->rx = w->x;
		w->ry = w->y;
		w->rw = w->w;
		w->rh = w->h;
		int ax = 0, ay = 0, aw = 0, ah = 0;
		wm_work_area(&ax, &ay, &aw, &ah);
		w->x = ax;
		w->y = ay;
		w->w = aw;
		w->h = ah;
		w->maximized = true;
	} else {
		/* a window whose saved rectangle is nonsense (never set, or the screen shrank) goes
		 * back to a sensible size instead of off the edge of the screen */
		if (w->rw < 60 || w->rh < 60) {
			w->rw = screen_w > 240 ? 240 : screen_w;
			w->rh = screen_h > 200 ? 200 : screen_h;
			w->rx = 40;
			w->ry = 40;
		}
		w->x = w->rx;
		w->y = w->ry;
		w->w = w->rw;
		w->h = w->rh;
		w->maximized = false;
	}
	/* a maximised window is drawn where it is, not mid-animation */
	w->anim = 0;
	w->ax = w->x;
	w->ay = w->y;
	w->aw = w->w;
	w->ah = w->h;
}

bool wm_maximized(const struct wm_window *w)
{
	return w && w->maximized;
}

void wm_set_window_icon(struct wm_window *w, const struct image *img)
{
	if (w)
		w->icon = img;
}

void wm_set_paint(struct wm_window *w, void (*fn)(struct surface *, void *, int, int, int, int),
		  void *ctx)
{
	if (!w)
		return;
	w->paint = fn;
	w->paint_ctx = ctx;
}

void wm_set_client_bg(struct wm_window *w, uint32_t colour)
{
	if (w)
		w->client_bg = colour;
}

void wm_set_wallpaper(const struct image *img)
{
	wallpaper = img;
}

const struct image *wm_wallpaper(void)
{
	return wallpaper;
}

void wm_set_title(struct wm_window *w, const char *title)
{
	if (!w || !title)
		return;
	size_t n = 0;
	while (title[n] && n < WM_TITLE_MAX) {
		w->title[n] = title[n];
		n++;
	}
	w->title[n] = '\0';
}

bool wm_close(int id)
{
	for (unsigned i = 0; i < count; i++) {
		if (windows[i].id != id)
			continue;
		for (unsigned k = i; k + 1 < count; k++)
			windows[k] = windows[k + 1];
		count--;
		if (focus >= (int)count)
			focus = (int)count - 1;
		return true;
	}
	return false;
}

void wm_close_owner(uint32_t owner)
{
	if (owner == 0)
		return;
	for (unsigned i = 0; i < count;) {
		if (windows[i].owner == owner)
			(void)wm_close(windows[i].id);
		else
			i++;
	}
}

struct wm_window *wm_find(int id)
{
	for (unsigned i = 0; i < count; i++)
		if (windows[i].id == id)
			return &windows[i];
	return NULL;
}

struct wm_window *wm_owner_window(uint32_t owner)
{
	for (unsigned i = 0; i < count; i++)
		if (windows[i].owner == owner)
			return &windows[i];
	return NULL;
}

void wm_raise(int id)
{
	for (unsigned i = 0; i < count; i++) {
		if (windows[i].id != id)
			continue;
		/* A window is about 45 KiB, far more than the kernel stack has room for, so the one
		 * being moved goes through a static scratch slot. On the stack it overflowed the stack
		 * and wrote over whatever physical memory sat below it. wm_raise is not reentrant, so
		 * one slot is enough. */
		memcpy(&raise_scratch, &windows[i], sizeof(raise_scratch));
		for (unsigned k = i; k + 1 < count; k++)
			windows[k] = windows[k + 1];
		windows[count - 1] = raise_scratch;
		focus = (int)count - 1;
		return;
	}
}

void wm_focus_next(void)
{
	if (count == 0) {
		focus = -1;
		return;
	}
	focus = (focus + 1) % (int)count;
	wm_raise(windows[focus].id);
}

struct wm_window *wm_hit(int x, int y)
{
	for (unsigned i = count; i > 0; i--) {
		struct wm_window *w = &windows[i - 1];
		if (x >= w->x && x < w->x + w->w && y >= w->y && y < w->y + w->h)
			return w;
	}
	return NULL;
}

unsigned wm_visible_rows(const struct wm_window *w)
{
	return w ? rows_of(w->h, w->dialog, w->no_buttons) : 0;
}

unsigned wm_content_cols(const struct wm_window *w)
{
	if (!w)
		return 0;
	/* the scrollbar's strip is not text: a line wraps a character early rather than running
	 * under the bar and being cut there */
	return cols_of(w->w - (w->dialog ? 0 : WM_SCROLL_W));
}

void wm_content_rect(const struct wm_window *w, int *x, int *y, int *cw, int *ch)
{
	if (!w)
		return;
	/* A chromeless window has no title bar and no border to inset from: its content is the whole
	 * rect. Insetting it anyway left a menu painting into a smaller box than its own window, with
	 * the window's background showing below the rows. */
	if (w->chromeless) {
		if (x)
			*x = w->x;
		if (y)
			*y = w->y;
		if (cw)
			*cw = w->w;
		if (ch)
			*ch = w->h;
		return;
	}
	if (x)
		*x = w->x + WM_BORDER + WM_PAD;
	if (y)
		*y = w->y + WM_BORDER + WM_TITLE_H + WM_PAD / 2;
	if (cw)
		*cw = w->w - 2 * (WM_BORDER + WM_PAD);
	if (ch)
		*ch = w->h - WM_TITLE_H - 2 * WM_BORDER - WM_PAD - WM_PAD / 2 -
		      ((w->dialog && !w->no_buttons) ? WM_BTN_ROW : 0);
}

static void new_line(struct wm_window *w)
{
	if (w->lines < WM_MAX_LINES) {
		w->lines++;
		w->line[w->lines - 1][0] = '\0';
	} else {
		/* the buffer is full: drop the oldest line and move the rest up, so a
		 * window that keeps printing scrolls instead of overwriting its last line */
		for (unsigned i = 1; i < WM_MAX_LINES; i++) {
			memcpy(w->line[i - 1], w->line[i], WM_MAX_COLS + 1);
			w->line_icon[i - 1] = w->line_icon[i];
		}
		w->line[WM_MAX_LINES - 1][0] = '\0';
	}
	w->line_icon[w->lines - 1] = NULL;
	w->col = 0;
	w->typing = true;
	scroll_to_end(w);
}

void wm_begin_line(struct wm_window *w)
{
	if (!w)
		return;
	if (w->lines == 0) {
		w->lines = 1;
		w->line[0][0] = '\0';
	}
	/* start a fresh line only when the last one already has something on it */
	if (w->line[w->lines - 1][0] != '\0')
		new_line(w);
	w->typing = true;
	w->col = 0;
	scroll_to_end(w);
}

/* The line is full. Break it at the last space it holds and carry the tail onto the next line,
 * so a word is never split across two lines: that is what made the shell's help output read as
 * garbage at the right edge, where a word was cut in half by a character-based wrap. */
static void wrap_line(struct wm_window *w)
{
	char tail[WM_MAX_COLS + 1];
	unsigned cut = 0;
	for (unsigned i = w->col; i > 0; i--) {
		if (w->line[w->lines - 1][i - 1] == ' ') {
			cut = i;
			break;
		}
	}
	unsigned tn = 0;
	if (cut > 0 && cut < w->col) {
		for (unsigned i = cut; i < w->col && tn < WM_MAX_COLS; i++)
			tail[tn++] = w->line[w->lines - 1][i];
		w->line[w->lines - 1][cut - 1] = '\0';
		w->col = cut - 1;
	}
	new_line(w);
	for (unsigned i = 0; i < tn; i++)
		w->line[w->lines - 1][i] = tail[i];
	w->line[w->lines - 1][tn] = '\0';
	w->col = tn;
}

void wm_putc(struct wm_window *w, char c)
{
	if (!w)
		return;
	if (!w->typing)
		wm_begin_line(w);
	unsigned cols = wm_content_cols(w);
	if (cols == 0)
		return;
	if (w->col >= cols)
		wrap_line(w);
	w->line[w->lines - 1][w->col++] = c;
	w->line[w->lines - 1][w->col] = '\0';
}

void wm_backspace(struct wm_window *w)
{
	if (!w || !w->typing || w->col == 0)
		return;
	w->line[w->lines - 1][--w->col] = '\0';
}

void wm_end_line(struct wm_window *w)
{
	if (!w)
		return;
	if (w->lines)
		w->line_kind[w->lines - 1] = w->pending_kind;
	w->typing = false;
	w->col = 0;
	/* the kind is one line's worth unless the caller sets it again */
	w->pending_kind = WM_LINE_PLAIN;
	scroll_to_end(w);
}

void wm_write(struct wm_window *w, const char *text, size_t len)
{
	if (!w || !text)
		return;
	if (!w->typing)
		wm_begin_line(w);
	for (size_t i = 0; i < len; i++)
		wm_putc(w, text[i]);
}

void wm_write_line(struct wm_window *w, const char *text)
{
	if (!w || !text)
		return;
	/* one call writes one line per '\n' in the text, so a caller may pass a block */
	size_t start = 0;
	for (size_t i = 0;; i++) {
		if (text[i] == '\n' || text[i] == '\0') {
			wm_write(w, text + start, i - start);
			wm_end_line(w);
			if (text[i] == '\0')
				break;
			start = i + 1;
		}
	}
}

void wm_set_line_kind(struct wm_window *w, uint8_t kind)
{
	if (!w)
		return;
	w->pending_kind = kind;
	if (w->lines)
		w->line_kind[w->lines - 1] = kind;   /* the line in progress takes it too */
}

void wm_clear(struct wm_window *w)
{
	if (!w)
		return;
	memset(w->line, 0, sizeof(w->line));
	memset(w->line_icon, 0, sizeof(w->line_icon));
	memset(w->line_kind, 0, sizeof(w->line_kind));
	w->pending_kind = WM_LINE_PLAIN;
	w->lines = 1;
	w->first = 0;
	w->col = 0;
	w->typing = false;
}

void wm_set_line_icon(struct wm_window *w, const struct image *img)
{
	if (!w || w->lines == 0)
		return;
	w->line_icon[w->lines - 1] = img;
}

void wm_set_status(const char *text)
{
	size_t n = 0;
	if (!text)
		text = "";
	while (text[n] && n < sizeof(status_text) - 1) {
		status_text[n] = text[n];
		n++;
	}
	status_text[n] = '\0';
}

const char *wm_status_text(void)
{
	return status_text;
}

void wm_set_perf(const char *text)
{
	if (!text)
		return;
	size_t i = 0;
	for (; text[i] && i + 1 < sizeof(perf_text); i++)
		perf_text[i] = text[i];
	perf_text[i] = '\0';
}

void wm_set_mods(const char *text)
{
	size_t i = 0;
	if (!text)
		text = "";
	while (text[i] && i + 1 < sizeof(mods_text)) {
		mods_text[i] = text[i];
		i++;
	}
	mods_text[i] = '\0';
}

void wm_set_key_debug(const char *text)
{
	size_t i = 0;
	if (!text)
		text = "";
	while (text[i] && i + 1 < sizeof(key_debug)) {
		key_debug[i] = text[i];
		i++;
	}
	key_debug[i] = '\0';
}

void wm_set_banner(const char *text)
{
	size_t n = 0;
	if (!text)
		text = "";
	while (text[n] && n < sizeof(banner) - 1) {
		banner[n] = text[n];
		n++;
	}
	banner[n] = '\0';
}

void wm_set_start(const char *label, const struct image *icon)
{
	size_t n = 0;
	if (label)
		while (label[n] && n < sizeof(start_label) - 1) {
			start_label[n] = label[n];
			n++;
		}
	start_label[n] = '\0';
	start_icon = icon;
}

void wm_set_clock(const char *text)
{
	size_t n = 0;
	if (text)
		while (text[n] && n < sizeof(clock_text) - 1) {
			clock_text[n] = text[n];
			n++;
		}
	clock_text[n] = '\0';
}

void wm_set_title_icon(const struct image *icon)
{
	title_icon = icon;
}


static int text_len(const char *t)
{
	int n = 0;
	if (t)
		while (t[n])
			n++;
	return n;
}

/* One button face: a rounded gradient with a 1px edge, used by the taskbar and dialogs. */
static void draw_button(struct surface *s, int x, int y, int w, int h, uint32_t hi, uint32_t lo,
			uint32_t edge)
{
	gui_round_rect(s, x, y, w, h, WM_RADIUS_BTN, edge, edge, 255, GUI_CORNER_ALL);
	gui_round_rect(s, x + 1, y + 1, w - 2, h - 2, WM_RADIUS_BTN - 1, hi, lo, 255,
		       GUI_CORNER_ALL);
}

/* ---------- the glass frame ---------- */

/* Rebuild the cached wallpaper. Cheap to call: it returns at once unless the wallpaper or the
 * screen changed, which is why the frame code can call it every frame. */
static void glass_build(void)
{
	if (!wallpaper || !wallpaper->px || wallpaper->w <= 0 || wallpaper->h <= 0 || screen_w < 64 ||
	    screen_h < 64) {
		glass_ready = false;
		return;
	}
	if (glass_ready && glass_from == wallpaper && glass_screen_w == screen_w &&
	    glass_screen_h == screen_h)
		return;
	int gw = screen_w / GLASS_DIV;
	int gh = screen_h / GLASS_DIV;
	if (gw > GLASS_MAX_W)
		gw = GLASS_MAX_W;
	if (gh > GLASS_MAX_H)
		gh = GLASS_MAX_H;
	if (gw < 8 || gh < 8) {
		glass_ready = false;
		return;
	}
	surf_init(&glass_sharp, glass_sharp_px, gw, gh, gw);
	surf_clip_reset(&glass_sharp);
	gui_blit_stretch(&glass_sharp, wallpaper, 0, 0, gw, gh);
	surf_init(&glass_blur, glass_blur_px, gw, gh, gw);
	surf_clip_reset(&glass_blur);
	gui_blit_stretch(&glass_blur, wallpaper, 0, 0, gw, gh);
	/* radius 4 at a third of the screen is about 12 pixels of the full screen: the softness
	 * Aero has, for a pass over a copy this small */
	gui_box_blur(&glass_blur, 0, 0, gw, gh, 4, glass_scratch);
	glass_blur_img.w = gw;
	glass_blur_img.h = gh;
	glass_blur_img.px = glass_blur_px;
	glass_blur_img.cap_px = (size_t)gw * (size_t)gh;
	glass_sharp_img.w = gw;
	glass_sharp_img.h = gh;
	glass_sharp_img.px = glass_sharp_px;
	glass_sharp_img.cap_px = (size_t)gw * (size_t)gh;
	glass_from = wallpaper;
	glass_screen_w = screen_w;
	glass_screen_h = screen_h;
	glass_ready = true;
}

/* The sharp wallpaper pixel under a screen point, for the corner cut. */
static uint32_t sharp_at(int px, int py)
{
	int gw = glass_sharp_img.w, gh = glass_sharp_img.h;
	int sx = screen_w > 0 ? (int)((long)px * gw / screen_w) : 0;
	int sy = screen_h > 0 ? (int)((long)py * gh / screen_h) : 0;
	if (sx < 0)
		sx = 0;
	if (sy < 0)
		sy = 0;
	if (sx >= gw)
		sx = gw - 1;
	if (sy >= gh)
		sy = gh - 1;
	return glass_sharp.px[(size_t)sy * (size_t)glass_sharp.pitch + sx];
}

/* One rounded corner of the glass: outside the round the pixel is the wallpaper itself, so the
 * corner is a cut in the glass and not a square of blur. */
static void glass_corner(struct surface *s, int px, int py, unsigned cov)
{
	if (cov >= 255 || px < s->cx0 || px >= s->cx1 || py < s->cy0 || py >= s->cy1)
		return;
	uint32_t *dst = s->px + (size_t)py * (size_t)s->pitch + px;
	/* with no wallpaper there is no sharp copy to cut back to, so the corner shows the desktop
	 * colour the frame was drawn over */
	uint32_t sharp = glass_ready ? sharp_at(px, py) : theme_current()->desktop;
	*dst = cov ? gui_mix(sharp, *dst, cov, 255) : sharp;
}

/* ---------- the live backdrop ---------- */

/*
 * Aero's glass blurs what is actually behind it at the moment it is drawn, not a picture of the
 * wallpaper. That is the difference between glass and a flat tint: through real glass the shape
 * of the window behind shows and its text cannot be read.
 *
 * The backdrop is the screen under the window, brought down by six to a buffer small enough to
 * blur, blurred by three box passes of radius 2 (which is about a 10 px Gaussian at the screen's
 * own scale), and then stretched back over the window with bilinear sampling so the result is
 * smooth rather than blocked. Nothing is cached, so a window dragged over another window shows
 * the second one moving through its frame.
 */
#define BD_MAX_W 176
#define BD_MAX_H 128
#define BD_DOWN  6
#define BD_PASSES 3
#define BD_RADIUS 2

static uint32_t bd_px[BD_MAX_W * BD_MAX_H];
static uint32_t bd_scratch[BD_MAX_W > BD_MAX_H ? BD_MAX_W : BD_MAX_H];
static struct surface bd;
static int bd_w, bd_h;

static bool backdrop_build(struct surface *s, int x, int y, int w, int h)
{
	if (!s || !s->px || w < 12 || h < 12)
		return false;
	int bw = w / BD_DOWN, bh = h / BD_DOWN;
	if (bw < 4)
		bw = 4;
	if (bh < 4)
		bh = 4;
	if (bw > BD_MAX_W)
		bw = BD_MAX_W;
	if (bh > BD_MAX_H)
		bh = BD_MAX_H;
	surf_init(&bd, bd_px, bw, bh, bw);
	surf_clip_reset(&bd);
	gui_downsample(&bd, s, x, y, w, h);
	for (int i = 0; i < BD_PASSES; i++)
		gui_box_blur(&bd, 0, 0, bw, bh, BD_RADIUS, bd_scratch);
	bd_w = bw;
	bd_h = bh;
	return true;
}

/* ---------- the caption buttons ---------- */

/* The three buttons at the right end of the title bar, in the order Windows puts them. */
#define WM_CAP_MIN   0
#define WM_CAP_MAX   1
#define WM_CAP_CLOSE 2
#define WM_CAP_COUNT 3

/* Where caption button `i` is, in screen coordinates. Drawing and hit testing both call this,
 * so a click can never land on a button other than the one under it. */
static void cap_button_rect(int x, int y, int ww, int i, int *bx, int *by, int *bw, int *bh)
{
	/* Three separate buttons, Luna's proportions: 20 x 18 in a 26 px bar, two pixels apart,
	 * three pixels in from the frame's right edge. The old single capsule gave each glyph
	 * about fourteen pixels, and at that width the box lost three of its edges and the X fell
	 * off the end of the window. Room first, then the glyph. */
	const int bwid = 20, gap = 2, bhei = 18;
	int right = x + ww - WM_BORDER - 3;
	int bx0 = right - (WM_CAP_COUNT - i) * bwid - (WM_CAP_COUNT - 1 - i) * gap;
	if (bx0 < x + WM_BORDER + 2)
		bx0 = x + WM_BORDER + 2;
	*bx = bx0;
	*by = y + WM_BORDER + (WM_TITLE_H - bhei) / 2;
	*bw = bwid;
	*bh = bhei;
}

bool wm_caption_rect(int id, int which, int *x, int *y, int *w, int *h)
{
	struct wm_window *win = wm_find(id);
	if (!win || which < 0 || which >= WM_CAP_COUNT)
		return false;
	cap_button_rect(win->x, win->y, win->w, which, x, y, w, h);
	return true;
}

/* The glyph inside a caption button: a bar, a square or a cross, 9 px across, drawn twice so it
 * carries a shadow and reads on glass of any brightness. */
static void cap_glyph(struct surface *s, int kind, int cx, int cy, uint32_t ink)
{
	/* One-pixel strokes, a pixel inside the button. Luna's three: a six-wide dash, a seven
	 * box, and two seven-pixel diagonals crossing. Nothing is drawn twice and nothing is
	 * thicker than a pixel, which is what keeps them legible at this size. */
	int gx = cx - 3, gy = cy - 3;
	if (kind == WM_CAP_MIN) {
		gui_fill_rect(s, gx, cy, 6, 2, ink);
	} else if (kind == WM_CAP_MAX) {
		gui_fill_rect(s, gx, gy, 7, 1, ink);
		gui_fill_rect(s, gx, gy + 6, 7, 1, ink);
		gui_fill_rect(s, gx, gy, 1, 7, ink);
		gui_fill_rect(s, gx + 6, gy, 1, 7, ink);
		gui_fill_rect(s, gx, gy + 1, 1, 5, ink);
	} else {
		for (int k = 0; k < 7; k++) {
			gui_pixel(s, gx + k, gy + k, ink);
			gui_pixel(s, gx + 6 - k, gy + k, ink);
		}
	}
}

/*
 * The caption group: one rounded capsule holding all three buttons, with thin dividers between
 * them, which is the shape Windows 7 has. `state` is 0 at rest, 1 under the pointer, 2 for a
 * close button under the pointer. An unfocused window's group is fainter and takes no hover.
 */
static void draw_caption_group(struct surface *s, int x, int y, int ww, int focused_win,
			       int hover_i, bool focused)
{
	if (ww < 96)
		return;
	for (int i = 0; i < WM_CAP_COUNT; i++) {
		int bx, by, bw, bh;
		cap_button_rect(x, y, ww, i, &bx, &by, &bw, &bh);
		const bool hov = focused && focused_win && hover_i == i;
		const bool close = i == WM_CAP_CLOSE;
		/* Luna's colours: the two that do things are blue, the one that ends the window is
		 * red, and every one of them lifts under the pointer */
		uint32_t top = close ? 0xE0705Au : 0x5B9BEAu;
		uint32_t bottom = close ? 0xB3311Bu : 0x2C6BC8u;
		if (hov) {
			top = close ? 0xF0856Fu : 0x79B2F2u;
			bottom = close ? 0xC13D24u : 0x3A7FDDu;
		}
		if (!focused) {
			top = close ? 0xB0604Eu : 0x5A7592u;
			bottom = close ? 0x8A3A28u : 0x38506Cu;
		}
		gui_round_rect(s, bx, by, bw, bh, 3, top, bottom, 255, GUI_CORNER_ALL);
		gui_hline(s, bx + 1, by, bw - 2, gui_mix(top, 0xFFFFFFu, 1, 2));
		gui_blend_rect(s, bx + 1, by + bh - 1, bw - 2, 1, 0x000000u, 180);
		cap_glyph(s, i, bx + bw / 2, by + bh / 2, 0xFFFFFFu);
	}
}

/* ---------- the Aero frame ---------- */

/*
 * Aero glass over a live backdrop: the blurred screen behind the window, multiplied by Aero's
 * pale cyan-blue, with a vertical gradient over it (lighter through the title bar, deeper toward
 * the bottom and the sides), a 1 px bright line along the outer top edge, a specular bloom across
 * the upper half of the bar, and a 1 px dark line where the client area meets the frame.
 *
 * An unfocused window is much more transparent, desaturated, without the bloom, and its title is
 * grey: the difference between the window with the keyboard and the ones without is most of the
 * effect.
 */
static void draw_glass_frame(struct surface *s, int x, int y, int ww, int wh,
			     const struct gui_theme *t, uint32_t tint, bool focused,
			     uint32_t client_bg)
{
	(void)tint;
	(void)t;
	int r = WM_RADIUS_WIN;
	/* the sharp pixels of the four rounded corners, saved before the glass covers them: the cut
	 * corner has to show what is really behind it */
	uint32_t corner[4][WM_RADIUS_WIN * WM_RADIUS_WIN];
	for (int cy = 0; cy < r; cy++) {
		for (int cx = 0; cx < r; cx++) {
			corner[0][cy * r + cx] = s->px[(size_t)(y + cy) * s->pitch + (x + cx)];
			corner[1][cy * r + cx] =
				s->px[(size_t)(y + cy) * s->pitch + (x + ww - r + cx)];
			corner[2][cy * r + cx] =
				s->px[(size_t)(y + wh - r + cy) * s->pitch + (x + cx)];
			corner[3][cy * r + cx] =
				s->px[(size_t)(y + wh - r + cy) * s->pitch + (x + ww - r + cx)];
		}
	}

	/* the shadow: wide, soft, mostly below the window, the way Aero's glow sits */
	gui_shadow_full(s, x - 3, y, ww + 6, wh + 6, r + 2, 7, focused ? 60u : 34u);

	/* the glass: the blurred backdrop, multiplied by Aero's pale blue */
	if (backdrop_build(s, x, y, ww, wh))
		gui_upsample_bilinear(s, &bd, x, y, ww, wh);
	else
		gui_fill_rect(s, x, y, ww, wh, 0x9FBEDA);
	/* Aero's bar holds one narrow band of colour whether the wallpaper behind it is bright
	 * sky or dark rock: the tint is a mix toward the colour measured off the reference, not a
	 * multiply of the backdrop, so the white title always has something to read against */
	gui_paint_rect(s, x, y, ww, wh, 0x6E8CABu, focused ? 158u : 140u);
	/* the depth: a vertical gradient over the tint, light at the top, deep at the bottom */
	for (int gy = 0; gy < wh; gy++) {
		uint32_t c = gui_mix(0xDCEBF8u, 0x4E6E92u, (unsigned)gy, (unsigned)wh);
		gui_paint_rect(s, x, y + gy, ww, 1, c, focused ? 56u : 46u);
	}
	/* the title bar, at the colours measured off the Windows 7 reference: deep blue-grey at
	 * the top edge, brightening to a light band two thirds down, then a shade darker where it
	 * meets the client. Blended at a high alpha so the bar holds its tone over any wallpaper,
	 * with the blurred backdrop still showing through the rest of the frame. */
	int bh = WM_TITLE_H + WM_BORDER;
	int lit = bh * 3 / 5;
	for (int gy = 0; gy < bh; gy++) {
		uint32_t c;
		if (gy < 2) {
			c = focused ? 0x596D83u : 0x6B7480u;
		} else if (gy < lit) {
			c = focused ? gui_mix(0x596D83u, 0x98A4B1u, (unsigned)(gy - 2),
					      (unsigned)(lit - 2))
				    : gui_mix(0x6B7480u, 0x9AA1A9u, (unsigned)(gy - 2),
					      (unsigned)(lit - 2));
		} else {
			c = focused ? gui_mix(0x98A4B1u, 0x6D8092u, (unsigned)(gy - lit),
					      (unsigned)(bh - lit))
				    : gui_mix(0x9AA1A9u, 0x767D86u, (unsigned)(gy - lit),
					      (unsigned)(bh - lit));
		}
		gui_paint_rect(s, x, y + gy, ww, 1, c, focused ? 224u : 184u);
	}
	if (!focused) {
		/* unfocused: grey and much more see-through, the way Aero fades the window behind */
		gui_paint_rect(s, x, y, ww, wh, 0x8A939Eu, 115u);
	}

	/* the three lines that sell the glass: a bright outer top edge, bright sides, a dark line
	 * along the bottom, and a dark line where the client area meets the frame */
	gui_paint_rect(s, x + r, y, ww - 2 * r, 1, 0xFFFFFFu, focused ? 140u : 90u);
	gui_paint_rect(s, x, y + r, 1, wh - r - 1, 0xFFFFFFu, focused ? 78u : 46u);
	gui_paint_rect(s, x + ww - 1, y + r, 1, wh - r - 1, 0xFFFFFFu, focused ? 78u : 46u);
	gui_paint_rect(s, x, y + wh - 1, ww, 1, 0x000000u, 100u);

	/* the corner cut: the sharp pixels saved above, blended over the round */
	for (int cy = 0; cy < r; cy++) {
		for (int cx = 0; cx < r; cx++) {
			unsigned c00 = gui_corner_cover(cx, cy, r);
			unsigned c10 = gui_corner_cover(r - 1 - cx, cy, r);
			unsigned c01 = gui_corner_cover(cx, r - 1 - cy, r);
			unsigned c11 = gui_corner_cover(r - 1 - cx, r - 1 - cy, r);
			uint32_t *p0 = s->px + (size_t)(y + cy) * s->pitch + (x + cx);
			uint32_t *p1 = s->px + (size_t)(y + cy) * s->pitch + (x + ww - r + cx);
			uint32_t *p2 = s->px + (size_t)(y + wh - r + cy) * s->pitch + (x + cx);
			uint32_t *p3 = s->px + (size_t)(y + wh - r + cy) * s->pitch + (x + ww - r + cx);
			uint32_t s0 = corner[0][cy * r + cx], s1 = corner[1][cy * r + cx];
			uint32_t s2 = corner[2][cy * r + cx], s3 = corner[3][cy * r + cx];
			if (c00 < 255)
				*p0 = c00 ? gui_mix(s0, *p0, c00, 255) : s0;
			if (c10 < 255)
				*p1 = c10 ? gui_mix(s1, *p1, c10, 255) : s1;
			if (c01 < 255)
				*p2 = c01 ? gui_mix(s2, *p2, c01, 255) : s2;
			if (c11 < 255)
				*p3 = c11 ? gui_mix(s3, *p3, c11, 255) : s3;
		}
	}
	/* the client area: opaque and square at the bottom, with a 1 px dark line where it meets
	 * the frame and a 1 px white highlight inside that */
	int cx0 = x + WM_BORDER, cy0 = y + WM_BORDER + WM_TITLE_H;
	int cw0 = ww - 2 * WM_BORDER, ch0 = wh - 2 * WM_BORDER - WM_TITLE_H;
	gui_fill_rect(s, cx0, cy0, cw0, ch0, client_bg);
	gui_paint_rect(s, cx0, cy0 - 1, cw0, 1, 0x1B2530u, 150u);
	gui_paint_rect(s, cx0, cy0, cw0, 1, 0xFFFFFFu, 120u);
	gui_blend_rect(s, cx0 - 1, cy0, 1, ch0, 0xFFFFFFu, 70);
	gui_blend_rect(s, cx0 + cw0, cy0, 1, ch0, 0xFFFFFFu, 70);
}

/* ---------- the animations ---------- */

static int lerp_i(int a, int b, unsigned e)
{
	return a + (int)(((long)(b - a) * (long)e) / 1000);
}

/* Ease-out: quick at the start, settling at the end, which is what a window opening looks like. */
static unsigned ease_out(unsigned p)
{
	if (p >= 1000)
		return 1000;
	unsigned inv = 1000 - p;
	return 1000 - (inv * inv) / 1000;
}

void wm_draw_rect(const struct wm_window *w, int *x, int *y, int *w_out, int *h_out)
{
	if (!w)
		return;
	bool anim = w->anim != 0;
	if (x)
		*x = anim ? w->ax : w->x;
	if (y)
		*y = anim ? w->ay : w->y;
	if (w_out)
		*w_out = anim ? w->aw : w->w;
	if (h_out)
		*h_out = anim ? w->ah : w->h;
}

static void anim_from_to(struct wm_window *w, int fx, int fy, int fw, int fh, int tx, int ty,
			 int tw, int th, unsigned kind, uint64_t ms, uint64_t dur)
{
	w->fx = fx;
	w->fy = fy;
	w->fw = fw;
	w->fh = fh;
	w->tx = tx;
	w->ty = ty;
	w->tw = tw;
	w->th = th;
	w->ax = fx;
	w->ay = fy;
	w->aw = fw;
	w->ah = fh;
	w->anim = kind;
	w->anim_start = ms;
	w->anim_ms = dur ? dur : 1;
}

/* A window opens from 70% of its size about its own centre. */
static void anim_open(struct wm_window *w, uint64_t ms)
{
	int ww = w->w * 7 / 10, wh = w->h * 7 / 10;
	if (ww < 40)
		ww = w->w;
	if (wh < 40)
		wh = w->h;
	anim_from_to(w, w->x + (w->w - ww) / 2, w->y + (w->h - wh) / 2, ww, wh, w->x, w->y, w->w,
		     w->h, 1, ms, WM_ANIM_MS);
}

void wm_set_glass(bool on)
{
	glass_on = on;
}

bool wm_glass(void)
{
	return glass_on;
}

void wm_set_animations(bool on)
{
	anim_on = on;
	if (!on) {
		/* switching animations off finishes whatever is running where it was going, so a
		 * window cannot be left half open, and a window that was closing leaves at once:
		 * otherwise it would stay in the list for ever with nothing to move it */
		int closed[WM_MAX_WINDOWS];
		unsigned nclosed = 0;
		for (unsigned i = 0; i < count; i++) {
			struct wm_window *w = &windows[i];
			if (!w->anim)
				continue;
			w->anim = 0;
			w->ax = w->x;
			w->ay = w->y;
			w->aw = w->w;
			w->ah = w->h;
			if (w->closing) {
				w->closing = false;
				if (nclosed < WM_MAX_WINDOWS)
					closed[nclosed++] = w->id;
			}
		}
		for (unsigned i = 0; i < nclosed; i++)
			wm_close(closed[i]);
	}
}

bool wm_animations(void)
{
	return anim_on;
}

bool wm_animating(void)
{
	for (unsigned i = 0; i < count; i++)
		if (windows[i].used && windows[i].anim)
			return true;
	return false;
}

void wm_tick(uint64_t ms)
{
	now_ms = ms;
	int closed[WM_MAX_WINDOWS];
	unsigned nclosed = 0;
	for (unsigned i = 0; i < count; i++) {
		struct wm_window *w = &windows[i];
		if (!w->anim)
			continue;
		uint64_t el = ms > w->anim_start ? ms - w->anim_start : 0;
		unsigned p = el >= w->anim_ms ? 1000 : (unsigned)(el * 1000 / w->anim_ms);
		unsigned e = ease_out(p);
		w->ax = lerp_i(w->fx, w->tx, e);
		w->ay = lerp_i(w->fy, w->ty, e);
		w->aw = lerp_i(w->fw, w->tw, e);
		w->ah = lerp_i(w->fh, w->th, e);
		if (p < 1000)
			continue;
		w->anim = 0;
		if (w->closing) {
			w->closing = false;
			if (nclosed < WM_MAX_WINDOWS)
				closed[nclosed++] = w->id;
		}
	}
	/* a closing window leaves once its animation has finished, and closing moves the array, so
	 * it happens after the walk above and never inside it */
	for (unsigned i = 0; i < nclosed; i++)
		wm_close(closed[i]);
}

bool wm_close_animated(int id)
{
	struct wm_window *w = wm_find(id);
	if (!w)
		return false;
	if (!anim_on || w->anim == 2)
		return wm_close(id);
	int cx = w->anim ? w->ax : w->x, cy = w->anim ? w->ay : w->y;
	int cw = w->anim ? w->aw : w->w, ch = w->anim ? w->ah : w->h;
	int tw = w->w * 7 / 10, th = w->h * 7 / 10;
	if (tw < 40)
		tw = w->w;
	if (th < 40)
		th = w->h;
	int tx = w->x + (w->w - tw) / 2, ty = w->y + (w->h - th) / 2;
	anim_from_to(w, cx, cy, cw, ch, tx, ty, tw, th, 2, now_ms, WM_ANIM_MS);
	w->closing = true;
	return true;
}

/* The content rectangle for a window drawn at this rectangle: wm_content_rect() for a window
 * whose animated rectangle is not its own. */
static void content_rect_at(const struct wm_window *w, int x, int y, int ww, int wh, int *cx,
			    int *cy, int *cw, int *ch)
{
	if (w->chromeless) {
		/* a menu has no title bar and no frame: its content is the whole rectangle, so the
		 * menu lays itself out against one number instead of guessing at two */
		if (cx)
			*cx = x;
		if (cy)
			*cy = y;
		if (cw)
			*cw = ww;
		if (ch)
			*ch = wh;
		return;
	}
	if (cx)
		*cx = x + WM_BORDER + WM_PAD;
	if (cy)
		*cy = y + WM_BORDER + WM_TITLE_H + WM_PAD / 2;
	if (cw)
		*cw = ww - 2 * (WM_BORDER + WM_PAD);
	if (ch)
		*ch = wh - WM_TITLE_H - 2 * WM_BORDER - WM_PAD - WM_PAD / 2 -
		      ((w->dialog && !w->no_buttons) ? WM_BTN_ROW : 0);
}

static void draw_window(struct surface *s, struct wm_window *w, bool focused,
			const struct gui_theme *t)
{
	int x, y, ww, wh;
	wm_draw_rect(w, &x, &y, &ww, &wh);
	if (w->chromeless) {
		/* a menu: a rounded pane of dark glass with a shadow, no bar and no buttons */
		int r = 8;
		gui_shadow_full(s, x - 2, y - 1, ww + 4, wh + 6, r + 2, 5, 90);
		gui_round_rect(s, x, y, ww, wh, r, 0x2C3E52u, 0x16202Cu, 240, GUI_CORNER_ALL);
		gui_blend_rect(s, x + r, y, ww - 2 * r, 1, 0xFFFFFFu, 150);
		gui_blend_rect(s, x, y + wh - 1, ww, 1, 0x000000u, 110);
		int cx, cy, cw, ch;
		content_rect_at(w, x, y, ww, wh, &cx, &cy, &cw, &ch);
		int k0 = s->cx0, k1 = s->cy0, k2 = s->cx1, k3 = s->cy1;
		surf_clip_push_intersect(s, cx, cy, cw, ch);
		if (w->paint)
			w->paint(s, w->paint_ctx, cx, cy, cw, ch);
		surf_clip_restore(s, k0, k1, k2, k3);
		return;
	}
	uint32_t edge = w->dialog ? t->dialog_frame : focused ? t->frame_focus : t->frame;
	uint32_t title_hi = focused ? t->title_focus_top : t->title_top;
	uint32_t title_lo = focused ? t->title_focus_bottom : t->title_bottom;
	/* the glass needs a wallpaper to blur and a window big enough to hold a frame */
	bool glass_frame = glass_on && ww > 40 && wh > 40;
	if (glass_frame) {
		glass_build();
		glass_frame = glass_ready;
	}

	if (glass_frame) {
		/* a dialog's frame colour is its own in the classic frame, and it stays its own
		 * through the glass: the tint is the frame colour the theme chose */
		draw_glass_frame(s, x, y, ww, wh, t, edge, focused,
				 w->client_bg ? w->client_bg : t->window_bg);
	} else {
		/* the classic frame: the soft shadow, then XP's border, rounded at the top */
		gui_shadow(s, x, y, ww, wh, WM_RADIUS_WIN, 3, 96);
		gui_round_rect(s, x, y, ww, wh, WM_RADIUS_WIN, edge, edge, 255, GUI_CORNER_TOP);
		gui_round_rect(s, x + WM_BORDER, y + WM_BORDER, ww - 2 * WM_BORDER,
			       wh - 2 * WM_BORDER, 0, w->client_bg ? w->client_bg : t->window_bg,
			       w->client_bg ? w->client_bg : t->window_bg, 255,
			       GUI_CORNER_TOP);
		/* No bevel line inside the frame. Measured on the native capture: the pixel just inside
		 * a focused window's frame is the client colour itself (236,233,216) and the bar's first
		 * row is the window's first row. The white line that used to be drawn here was ours. */
		/* the title bar: the theme's measured ramp when it has one, scanline by scanline,
		 * rounded at the top corners and square at the bottom. The corner rows are drawn
		 * inside the arc so the frame's own edge still shows round them. */
		const uint32_t *tramp = focused ? t->title_ramp : t->title_ramp_off;
		unsigned tramp_n = focused ? t->title_ramp_n : t->title_ramp_off_n;
		if (tramp && tramp_n >= 2) {
			const int rad = WM_RADIUS_WIN;
			const int bar_h = WM_TITLE_H + WM_BORDER;   /* the bar is the window's top edge */
			for (int gy = 0; gy < bar_h; gy++) {
				int inset = 0;
				if (gy < rad) {
					int dy = rad - gy;
					int k = 0;
					while (k * k <= rad * rad - dy * dy)
						k++;
					inset = rad - (k - 1);
				}
				uint32_t c = ramp_row(tramp, tramp_n, gy, bar_h, tramp[0],
						      tramp[tramp_n - 1]);
				gui_hline(s, x + inset, y + gy, ww - 2 * inset, c);
			}
		} else {
			gui_round_rect(s, x + WM_BORDER, y + WM_BORDER, ww - 2 * WM_BORDER,
				       WM_TITLE_H, WM_RADIUS_WIN - WM_BORDER, title_hi, title_lo,
				       255, GUI_CORNER_TOP);
			gui_hline(s, x + WM_BORDER + 2, y + WM_BORDER + 1,
				  ww - 2 * WM_BORDER - 4, gui_mix(title_hi, 0xFFFFFFu, 1, 2));
		}
	}

	/* the caption group: one capsule holding minimise, maximise and close */
	int cap_left = x + ww - WM_BORDER;
	draw_caption_group(s, x, y, ww, cap_hover_win == w->id, cap_hover_idx, focused);
	if (ww >= 96) {
		int bx, by, bw, bh;
		cap_button_rect(x, y, ww, WM_CAP_MIN, &bx, &by, &bw, &bh);
		cap_left = bx - 6;
	}

	/* the title: centred in the bar, white with a soft dark shadow, the app's icon at the left */
	int avail_l = x + WM_BORDER + 6;
	int avail_r = cap_left;
	if (title_icon) {
		gui_blit_image(s, title_icon, avail_l, y + (WM_TITLE_H + WM_BORDER - WM_ICON) / 2,
			       WM_ICON, WM_ICON);
		avail_l += WM_ICON + 6;
	}
	/* An unfocused title is the same words in the lighter face and a paler ink: the measured
	 * capture's unfocused bar carries a near-white title with no shadow, not a grey one. */
	const struct font_ui *tf = focused ? &font_bold : &font_ui;
	int tn = text_len(w->title);
	int room = avail_r - avail_l;
	if (room < 0)
		room = 0;
	tn = (int)fnt_len_fit(tf, w->title, (size_t)tn, room);
	if (tn > 0) {
		int tw = fnt_width(tf, w->title, (size_t)tn);
		int tx = avail_l + (room - tw) / 2;
		int ty0 = y + (WM_TITLE_H + WM_BORDER - tf->line_height) / 2;
		uint32_t ink = focused ? 0xFFFFFFu : 0xF0F4FBu;
		/* the glow: the same words a pixel to each side in a dark blue, so the letters sit in
		 * the glass instead of on it, then the shadow, then the white */
		if (focused) {
			fnt_draw(s, tf, tx - 1, ty0, w->title, (size_t)tn, 0x0A1883u);
			fnt_draw(s, tf, tx + 1, ty0, w->title, (size_t)tn, 0x0A1883u);
			fnt_draw(s, tf, tx, ty0 - 1, w->title, (size_t)tn, 0x0A1883u);
			fnt_draw(s, tf, tx, ty0 + 1, w->title, (size_t)tn, 0x0A1883u);
		}
		if (focused)
			fnt_draw(s, tf, tx + 1, ty0 + 1, w->title, (size_t)tn, 0x0A1883u);
		fnt_draw(s, tf, tx, ty0, w->title, (size_t)tn, ink);
	}

	/* the content, clipped to the window, at the rectangle it is drawn at */
	int cx, cy, cw, ch;
	content_rect_at(w, x, y, ww, wh, &cx, &cy, &cw, &ch);
	int save0 = s->cx0, save1 = s->cy0, save2 = s->cx1, save3 = s->cy1;
	surf_clip_push_intersect(s, cx, cy, cw, ch);
	if (w->image)
		gui_blit_image(s, w->image, cx, cy, cw, ch);
	if (w->paint)
		w->paint(s, w->paint_ctx, cx, cy, cw, ch);
	unsigned rows = wm_visible_rows(w);
	/* the text stops where the scrollbar starts, so a long line is clipped rather than drawn
	 * under the bar */
	int text_w = cw;
	{
		int bx = 0, by = 0, bw = 0, bh = 0;
		if (wm_scrollbar_rect(w, &bx, &by, &bw, &bh))
			text_w = cw - WM_SCROLL_W;
	}
	int ts0 = s->cx0, ts1 = s->cy0, ts2 = s->cx1, ts3 = s->cy1;
	surf_clip_push_intersect(s, cx, cy, text_w, ch);
	for (unsigned r = 0; r < rows; r++) {
		unsigned idx = w->first + r;
		if (idx >= w->lines)
			break;
		int lx = cx;
		if (w->line_icon[idx]) {
			gui_blit_image(s, w->line_icon[idx], cx, cy + (int)r * WM_LINE_H, WM_ICON,
				       WM_ICON);
			lx = cx + WM_ICON + WM_PAD;
		}
		size_t n = 0;
		while (w->line[idx][n])
			n++;
		fnt_draw(s, &font_mono, lx, cy + (int)r * WM_LINE_H, w->line[idx], n,
			 w->line_kind[idx] == WM_LINE_INPUT ? t->accent : t->window_text);
	}
	/* the caret, when a line is being typed and this window has the focus */
	if (focused && w->typing && w->lines) {
		int r = (int)((w->lines - 1) - w->first);
		if (r >= 0 && (unsigned)r < rows) {
			int px = cx + fnt_width(&font_mono, w->line[w->lines - 1], w->col);
			int py = cy + r * WM_LINE_H + (WM_LINE_H - GUI_FONT_H) / 2;
			/* a block cursor: the accent behind the cell and the character over it, the way
			 * a terminal looks while it waits for you to type */
			gui_fill_rect(s, px, py, GUI_FONT_W, GUI_FONT_H, t->accent);
			size_t rest = 0;
			while (w->line[w->lines - 1][w->col + rest])
				rest++;
			if (rest)
				fnt_draw(s, &font_mono, px, py, w->line[w->lines - 1] + w->col,
					 rest, t->accent_text);
		}
	}
	surf_clip_restore(s, ts0, ts1, ts2, ts3);

	/* the scrollbar, over the right edge of the content */
	{
		int sx = 0, sy = 0, sw = 0, sh = 0;
		if (wm_scrollbar_rect(w, &sx, &sy, &sw, &sh)) {
			gui_fill_rect(s, sx, sy, sw, sh, t->button_lo);
			gui_frame(s, sx, sy, sw, sh, t->frame);
			/* the arrows: a small block at each end, dimmed when there is nowhere to go */
			bool up = w->first > 0;
			bool down = w->first < w->lines - rows;
			gui_fill_rect(s, sx + 3, sy + 4, sw - 6, 4,
				      up ? t->button_text : gui_mix(t->button_lo, t->frame, 1, 2));
			gui_fill_rect(s, sx + 3, sy + sh - 8, sw - 6, 4,
				      down ? t->button_text : gui_mix(t->button_lo, t->frame, 1, 2));
			int track = sh - 2 * WM_SCROLL_W;
			if (track > 0) {
				int thumb = (int)(((long)track * (long)rows) /
						  (long)(w->lines ? w->lines : 1));
				if (thumb < 10)
					thumb = 10;
				if (thumb > track)
					thumb = track;
				unsigned most = w->lines - rows;
				int pos = most ? (int)(((long)track * (long)w->first) /
						       (long)most) : 0;
				if (pos + thumb > track)
					pos = track - thumb;
				gui_round_rect(s, sx + 2, sy + WM_SCROLL_W + pos, sw - 4, thumb, 4,
					       t->accent, gui_mix(t->accent, t->frame, 1, 3), 255,
					       GUI_CORNER_ALL);
			}
		}
	}
	surf_clip_restore(s, save0, save1, save2, save3);

	/* a dialog gets a button row at the bottom: one right-aligned OK button. A menu turns it
	 * off: it draws its own rows to the bottom edge, and the OK button used to eat the last
	 * three of them, so the Start menu's tail (Lights Out, About, Close) was never drawn. */
	if (w->dialog && !w->no_buttons) {
		const char *label = "OK";
		int ln = 2;
		int bw = fnt_width(&font_ui, label, (size_t)ln) + 24;
		int bh = WM_BTN_ROW - 8;
		int bx = x + ww - WM_BORDER - WM_PAD - bw;
		int by = y + wh - WM_BORDER - WM_PAD - bh;
		draw_button(s, bx, by, bw, bh, t->button_hi, t->button_lo, t->frame);
		fnt_draw(s, &font_ui, bx + (bw - fnt_width(&font_ui, label, (size_t)ln)) / 2,
			 by + (bh - font_ui.line_height) / 2, label, (size_t)ln, t->button_text);
	}
}

int wm_sidebar_width(void)
{
	return screen_w >= WM_SIDEBAR_MIN_SCREEN ? WM_SIDEBAR_W : 0;
}

/* A translucent card: the glass the sidebar's gadgets sit on. */
static void draw_card(struct surface *s, int x, int y, int w, int h)
{
	if (w <= 2 || h <= 2)
		return;
	gui_round_rect(s, x, y, w, h, 6, 0xFFFFFFu, 0xFFFFFFu, 34, GUI_CORNER_ALL);
	gui_hline(s, x + 4, y, w - 8, 0xFFFFFFu);
}

/* Text wrapped a word at a time into `w` pixels, at most `max_lines` lines. Returns how many
 * lines it drew, so a caller laying out a card can put the next thing under the last line
 * instead of guessing where the text ended. */
static int draw_wrapped(struct surface *s, const struct font_ui *f, int x, int y, int w,
			int max_lines, const char *text, uint32_t colour)
{
	if (!text || !text[0] || w <= 0 || max_lines <= 0)
		return 0;
	int line = 0, cx = x, cy = y;
	const char *p = text;
	while (*p && line < max_lines) {
		while (*p == ' ')
			p++;
		if (!*p)
			break;
		const char *word = p;
		while (*p && *p != ' ')
			p++;
		size_t wn = (size_t)(p - word);
		size_t fit = fnt_len_fit(f, word, wn, w - (cx - x));
		if (fit < wn && cx > x) {          /* it does not fit: break before the word */
			line++;
			if (line >= max_lines)
				break;
			cx = x;
			cy += f->line_height;
			fit = fnt_len_fit(f, word, wn, w);
		}
		if (fit == 0) {
			fit = fnt_len_fit(f, word, wn, w);
			if (fit == 0)
				break;
		}
		fnt_draw(s, f, cx, cy, word, fit, colour);
		cx += fnt_width(f, word, fit);
		if (fit < wn)
			break;                     /* the rest of that word did not fit either */
		cx += fnt_width(f, " ", 1);    /* the space the word was separated by */
	}
	return line + 1;
}

/*
 * The sidebar: a pane of the same glass as the window frames, holding the clock, the status line
 * and the system card.
 *
 * Every card draws inside a clip rectangle of its own box, and each line is placed under the one
 * before it, stopping when the next line would not fit. That is the fix for what the owner saw:
 * two of the system lines were drawn at the same y (so they printed on top of each other) and
 * nothing was clipped to the card (so a wrapped status ran out of the panel and over the
 * wallpaper).
 */
static void draw_sidebar(struct surface *s, const struct gui_theme *t)
{
	int w = wm_sidebar_width();
	int ax = 0, ay = 0, aw = 0, ah = 0;
	wm_work_area(&ax, &ay, &aw, &ah);
	(void)ax;
	(void)aw;
	int body = ah;
	if (!w || body < 200 || s->w < w + 200)
		return;
	int x = s->w - w - 8;
	int y = ay + 8;
	int h = body - 16;
	int r = 10;
	gui_shadow_full(s, x, y, w, h, r, 3, 80);
	/* the glass: the wallpaper behind the panel, blurred, then a dark tint so white text reads
	 * on it whatever the wallpaper is doing */
	if (backdrop_build(s, x, y, w, h))
		gui_upsample_bilinear(s, &bd, x, y, w, h);
	else
		gui_fill_rect(s, x, y, w, h, 0x1A2431u);
	for (int gy = 0; gy < h; gy++) {
		uint32_t c = gui_mix(0x2E3F52u, 0x0A1018u, (unsigned)gy, (unsigned)h);
		gui_blend_rect(s, x, y + gy, w, 1, c, 230);
	}
	/* the corner cut, then the bright edge that makes it read as a pane of glass */
	for (int cy = 0; cy < r; cy++) {
		for (int cx = 0; cx < r; cx++) {
			glass_corner(s, x + cx, y + cy, gui_corner_cover(cx, cy, r));
			glass_corner(s, x + w - r + cx, y + cy, gui_corner_cover(r - 1 - cx, cy, r));
			glass_corner(s, x + cx, y + h - r + cy, gui_corner_cover(cx, r - 1 - cy, r));
			glass_corner(s, x + w - r + cx, y + h - r + cy,
				     gui_corner_cover(r - 1 - cx, r - 1 - cy, r));
		}
	}
	gui_blend_rect(s, x + r, y, w - 2 * r, 1, 0xFFFFFFu, 160);
	gui_blend_rect(s, x + r, y + h - 1, w - 2 * r, 1, 0x000000u, 90);

	int px = x + 7, pw = w - 14;
	int cy = y + 7;

	/* the clock */
	int chh = 54;
	draw_card(s, px, cy, pw, chh);
	{
		int k0 = s->cx0, k1 = s->cy0, k2 = s->cx1, k3 = s->cy1;
		surf_clip_push_intersect(s, px, cy, pw, chh);
		const char *ct = clock_text[0] ? clock_text : "--:--";
		int cn = text_len(ct);
		size_t fit = fnt_len_fit(&font_bold, ct, (size_t)cn, pw - 10);
		int tw = fnt_width(&font_bold, ct, fit);
		fnt_draw(s, &font_bold, px + (pw - tw) / 2, cy + (chh - font_bold.line_height) / 2,
			 ct, fit, 0xFFFFFFu);
		surf_clip_restore(s, k0, k1, k2, k3);
	}
	cy += chh + 6;

	/* the status: wrapped, and clipped to the card so it can never spill onto the wallpaper */
	int shh = 104;
	draw_card(s, px, cy, pw, shh);
	{
		int k0 = s->cx0, k1 = s->cy0, k2 = s->cx1, k3 = s->cy1;
		surf_clip_push_intersect(s, px, cy, pw, shh);
		fnt_draw(s, &font_ui, px + 6, cy + 5, "Status", 6, 0xDCE7F2u);
		int ty = cy + 5 + font_ui.line_height + 2;
		int maxl = (cy + shh - 4 - ty) / font_ui.line_height;
		if (maxl < 1)
			maxl = 1;
		draw_wrapped(s, &font_ui, px + 6, ty, pw - 12, maxl,
			     status_text[0] ? status_text : "ready", 0xFFFFFFu);
		surf_clip_restore(s, k0, k1, k2, k3);
	}
	cy += shh + 6;

	/* the system card: the version banner, the theme, then whatever the shell reported. Each
	 * line goes under the one before it and the loop stops at the card's bottom edge. */
	int syh = body - (cy - y) - 8;
	if (syh >= 46) {
		draw_card(s, px, cy, pw, syh);
		int k0 = s->cx0, k1 = s->cy0, k2 = s->cx1, k3 = s->cy1;
		surf_clip_push_intersect(s, px, cy, pw, syh);
		int ty = cy + 5;
		fnt_draw(s, &font_ui, px + 6, ty, "System", 6, 0xDCE7F2u);
		/* the system's own mark and name, on the dark card: the bright cloth colourway */
		mark_draw(s, px + pw - 26, cy + 4, 18, &mark_ink_bright);
		/* the name beside the heading, not over the line under it */
		mark_word(s, px + 6 + 6 * 8 + 10, cy + 5, 1, pw - (6 + 6 * 8 + 10) - 30, 0xFFFFFFu,
			  0x101820u);
		ty += font_ui.line_height + 2;
		int maxl = (cy + syh - 3 - ty) / font_ui.line_height;
		if (maxl < 1)
			maxl = 1;
		int used = draw_wrapped(s, &font_ui, px + 6, ty, pw - 12, maxl > 2 ? 2 : maxl,
					banner[0] ? banner : "Emberix", 0xFFFFFFu);
		ty += used * font_ui.line_height;
		const char *extra[4];
		unsigned nx = 0;
		extra[nx++] = t->name;
		if (mods_text[0])
			extra[nx++] = mods_text;
		if (perf_text[0])
			extra[nx++] = perf_text;
		if (key_debug[0])
			extra[nx++] = key_debug;
		for (unsigned i = 0; i < nx; i++) {
			if (ty + font_ui.line_height > cy + syh - 3)
				break;
			draw_wrapped(s, &font_ui, px + 6, ty, pw - 12, 1, extra[i], 0xFFFFFFu);
			ty += font_ui.line_height;
		}
		surf_clip_restore(s, k0, k1, k2, k3);
	}
}
/* The start button's width, from the label and its picture: drawing and hit testing both use
 * this, so a click lands where the button is drawn. */
static int start_button_width(void)
{
	if (!start_label[0])
		return 0;
	int n = text_len(start_label);
	/* the flag, the gap after it, the label and the padding after that: the Luna button is a
	 * band flush with the screen's left edge, rounded on its right, and drawing uses these same
	 * four numbers so a click lands where the button is drawn */
	(void)n;
	return uu(96);                  /* the target's start button, in its own units */
}

static bool task_button_rect(int bar_w, unsigned i, int *bx, int *bw);

/* ---------- the bar's parts, wherever it is docked ----------
 * The drawing and the hit tests both ask these, so moving the bar to another edge cannot leave
 * a button behind: a rect is computed once, from the table, and used by both. */

static bool tb_is_vertical(void)
{
	return tb.dock == TB_DOCK_LEFT || tb.dock == TB_DOCK_RIGHT;
}

/* How much of a vertical bar's length the tray and the clock take: the icons stacked, the clock
 * under them, and the padding above and below. */
static int tb_tray_span(void)
{
	unsigned n = wm_tray_count();
	int span = 2 * uu(4);
	if (n)
		span += (int)n * tray_icon_w() + (int)(n - 1) * uu(2);
	if (clock_text[0])
		/* the clock is turned, so the room it needs is the length of its text, not the
		 * height of a line */
		span += fnt_width(&font_ui, clock_text, (size_t)text_len(clock_text)) + uu(2);
	return span;
}

/* The start button. On a horizontal bar it is the target's pill at the bar's near end; on a
 * vertical one it is the square at the top with the mark centred, because a bar that narrow has
 * no room for a label. */
static void tb_start_rect(int w, int h, int *x, int *y, int *rw, int *rh)
{
	int bx = 0, by = 0, bw = 0, bh = 0;
	tb_rect(w, h, &bx, &by, &bw, &bh);
	if (!tb_is_vertical()) {
		*x = bx; *y = by; *rw = start_button_width(); *rh = bh;
		return;
	}
	*x = bx; *y = by; *rw = bw; *rh = bw;
	if (*rh > bh / 3)
		*rh = bh / 3;              /* the square never eats the bar */
}

/* Where task button `slot` is, or false when the bar has no room for it. Horizontal: a row of
 * buttons after the start button. Vertical: a stack of them under it, above the tray. */
static bool tb_task_rect(int w, int h, unsigned slot, int *x, int *y, int *rw, int *rh)
{
	int bx = 0, by = 0, bw = 0, bh = 0;
	tb_rect(w, h, &bx, &by, &bw, &bh);
	if (!tb_is_vertical()) {
		int tx = 0, tw = 0;
		if (!task_button_rect(w, slot, &tx, &tw))
			return false;
		*x = tx; *y = by + uu(4); *rw = tw; *rh = uu(21);
		return true;
	}
	int sx = 0, sy = 0, sw = 0, sh = 0;
	tb_start_rect(w, h, &sx, &sy, &sw, &sh);
	int top = sy + sh + uu(4);
	int bottom = by + bh - tb_tray_span();
	int row = uu(21);
	int row_y = top;
	unsigned s = 0;
	for (unsigned k = 0; k < count; k++) {
		if (windows[k].overlay)
			continue;
		if (s == slot) {
			if (row_y + row > bottom)
				return false;
			*x = bx + uu(4); *y = row_y; *rw = bw - 2 * uu(4); *rh = row;
			return true;
		}
		row_y += row + uu(3);
		s++;
	}
	return false;
}

/* The tray's field on a vertical bar: the bottom of it, under the task buttons. */
static void tb_tray_rect(int w, int h, int *x, int *y, int *rw, int *rh)
{
	int bx = 0, by = 0, bw = 0, bh = 0;
	tb_rect(w, h, &bx, &by, &bw, &bh);
	int span = tb_tray_span();
	if (span > bh / 2)
		span = bh / 2;
	*x = bx; *y = by + bh - span; *rw = bw; *rh = span;
}

/* Where the task button for window `i` is, or false when the bar has no room for it. */
static bool task_button_rect(int bar_w, unsigned i, int *bx, int *bw)
{
	int x = uu(8);
	int sw = start_button_width();
	if (sw)
		x += sw + uu(6);
	int tray_w = wm_tray_width();
	if (clock_text[0])
		tray_w += fnt_width(&font_ui, clock_text, (size_t)text_len(clock_text)) +
			  3 * WM_PAD;
	unsigned slot = 0;
	for (unsigned k = 0; k < count; k++) {
		if (windows[k].overlay)
			continue;              /* a menu owned by the bar is not a button */
		int n = text_len(windows[k].title);
		bool has_icon = windows[k].icon || title_icon;
		int w = 2 * uu(8) + (has_icon ? uu(16) + uu(6) : 0) +
			fnt_width(&font_ui, windows[k].title, (size_t)n);
		if (w > uu(190))
			w = uu(190);
		if (x + w > bar_w - uu(8) - tray_w - uu(8))
			return false;
		if (slot == i) {
			*bx = x;
			*bw = w;
			return true;
		}
		x += w + uu(3);
		slot++;
	}
	return false;
}

/* The Emberix mark: a checkered flag. It is drawn from the size it is given rather than from a
 * picture, so the same code serves the start orb at 14 px and anything larger, and there is no
 * image to keep in step. The proportions are chosen for the small sizes: a bold pole, two rows of
 * three squares and nothing thinner than two pixels, so it still reads as a flag in a 24 px orb
 * instead of turning to grey mush. The squares alternate white and a deep navy, and the dark ones
 * sit straight on the orb's blue, so there is no plate behind the mark. */
/* The taskbar: a glass bar along the bottom of the screen, the start orb at the left, one button
 * per window and the clock in its tray at the right. The bar samples the same blurred wallpaper
 * the window frames use, so it is part of the same glass, and it is dark enough that the white
 * text on it always reads. */
/* One scanline of a measured ramp, stretched over the bar's height: the target's bar was 29
 * rows and ours is 30, and a theme that carries no ramp gets the plain two-colour mix. */
static uint32_t ramp_row(const uint32_t *r, unsigned n, int gy, int h, uint32_t top, uint32_t bot)
{
	if (!r || n < 2)
		return h > 1 ? gui_mix(top, bot, (unsigned)gy, (unsigned)h) : top;
	if (h <= 1)
		return r[0];
	long i = (long)gy * (long)(n - 1) / (long)(h - 1);
	if (i < 0)
		i = 0;
	if ((unsigned long)i >= n)
		i = (long)n - 1;
	return r[i];
}

/* A bar docked to the left or the right: the same parts, laid out down the screen instead of
 * across it. The start button is the square at the top, the task buttons stack under it, the
 * tray and the clock sit at the bottom, and the ramp runs across the bar so the lit edge faces
 * the desktop. */
static void draw_taskbar_vertical(struct surface *s, const struct gui_theme *t)
{
	int bx = 0, by = 0, bw = 0, bh = 0;
	tb_rect(s->w, s->h, &bx, &by, &bw, &bh);
	bool left = tb.dock == TB_DOCK_LEFT;
	if (left)
		gui_shadow_full(s, bx + bw, by, 3, bh, 3, 0, 70);
	else
		gui_shadow_full(s, bx - 3, by, 3, bh, 3, 0, 70);
	for (int gx = 0; gx < bw; gx++) {
		int rx = left ? bw - 1 - gx : gx;
		gui_blend_rect(s, bx + gx, by, 1, bh,
			       ramp_row(t->bar_ramp, t->bar_ramp_n, rx, bw,
					t->taskbar_top, t->taskbar_bottom), 255);
	}
	gui_blend_rect(s, left ? bx + bw - 1 : bx, by, 1, bh, 0x000000u, 70);

	if (start_label[0]) {
		int sx = 0, sy = 0, sw = 0, sh = 0;
		tb_start_rect(s->w, s->h, &sx, &sy, &sw, &sh);
		gui_round_rect(s, sx, sy, sw, sh, 6, 0x285073u, 0x042045u, 255,
			       left ? GUI_CORNER_TR : GUI_CORNER_TL);
		gui_round_rect(s, sx + 1, sy + 1, sw - 2, sh / 3, 5, 0x7FA6C4u, 0x3F6C8Eu, 110,
			       left ? GUI_CORNER_TR : GUI_CORNER_TL);
		gui_blend_rect(s, sx + 3, sy + sh - 1, sw - 6, 1, 0x000000u, 90);
		mark_draw_spark(s, sx + (sw - 16) / 2, sy + (sh - 16) / 2, 16);
	}

	unsigned slot = 0;
	for (unsigned i = 0; i < count; i++) {
		if (windows[i].overlay)
			continue;
		int x = 0, y = 0, w = 0, h = 0;
		if (!tb_task_rect(s->w, s->h, slot, &x, &y, &w, &h))
			break;
		slot++;
		bool lit = (int)i == focus;
		bool hov = cur_on && cur_x >= x && cur_x < x + w && cur_y >= y && cur_y < y + h;
		uint32_t face_hi = 0x4A8BF5u, face_lo = 0x2F6BE0u;
		if (hov && !lit) {
			face_hi = 0x63A0F8u;
			face_lo = 0x3C7DEFu;
		}
		if (lit) {
			face_hi = 0x2B5FC8u;
			face_lo = 0x3F79DEu;
		}
		gui_round_rect(s, x, y, w, h, 3, face_hi, face_lo, 255, GUI_CORNER_ALL);
		gui_blend_rect(s, x + 2, y, w - 4, 1, lit ? 0x000000u : 0xFFFFFFu, lit ? 120u : 170u);
		gui_blend_rect(s, x + 2, y + h - 1, w - 4, 1, lit ? 0xFFFFFFu : 0x000000u, 90);
		const struct image *ic = windows[i].icon;
		int ix = x + uu(4);
		if (ic) {
			gui_blit_image(s, ic, ix, y + (h - WM_ICON) / 2, WM_ICON, WM_ICON);
			ix += WM_ICON + uu(4);
		} else {
			mark_draw_spark(s, ix, y + (h - 16) / 2, 16);
			ix += 16 + uu(4);
		}
		int n = text_len(windows[i].title);
		size_t fit = fnt_len_fit(&font_ui, windows[i].title, (size_t)n, w - (ix - x) - uu(4));
		int ty2 = y + (h - font_ui.line_height) / 2;
		fnt_draw(s, &font_ui, ix + 1, ty2 + 1, windows[i].title, fit, 0x123A78u);
		fnt_draw(s, &font_ui, ix, ty2, windows[i].title, fit, 0xFFFFFFu);
	}

	int tx = 0, ty3 = 0, tw2 = 0, th2 = 0;
	tb_tray_rect(s->w, s->h, &tx, &ty3, &tw2, &th2);
	if (wm_tray_count() || clock_text[0]) {
		for (int gy = 0; gy < th2; gy++)
			gui_blend_rect(s, tx, ty3 + gy, tw2, 1,
				       ramp_row(t->tray_ramp, t->tray_ramp_n, gy, th2,
						t->tray, t->taskbar_bottom), 255);
		gui_blend_rect(s, tx, ty3, tw2, 1, 0xBFD4E8u, 90);
		int iy = ty3 + uu(4);
		for (unsigned k = 0; k < WM_TRAY_MAX; k++) {
			if (!tray[k].live)
				continue;
			int icx = tx + (tw2 - tray_icon_w()) / 2;
			if (tray[k].icon)
				gui_blit_image(s, tray[k].icon, icx, iy, tray_icon_w(), tray_icon_w());
			else
				mark_draw_spark(s, icx, iy, tray_icon_w());
			iy += tray_icon_w() + uu(2);
		}
		if (clock_text[0]) {
			/* turned a quarter turn and read bottom to top: a 29 px bar has no room for
			 * the clock across it, and shortening the text would throw the zone away */
			int n = text_len(clock_text);
			int run = th2 - 2 * uu(4);
			size_t fit = fnt_len_fit(&font_ui, clock_text, (size_t)n, run);
			/* centred on the line box, not the ascent: adding the ascent pushed the turned
			 * glyphs a constant 13 px toward +x, off the bar and onto the window at 29 px */
			int cx = tx + (tw2 - font_ui.line_height) / 2;
			int cbot = ty3 + th2 - uu(4);
			fnt_draw_up(s, &font_ui, cx + 1, cbot + 1, clock_text, fit, 0x0A1118u);
			fnt_draw_up(s, &font_ui, cx, cbot, clock_text, fit, 0xFFFFFFu);
		}
	}
}

static void draw_taskbar(struct surface *s, const struct gui_theme *t)
{
	if (tb_is_vertical()) {
		draw_taskbar_vertical(s, t);
		return;
	}
	int bx0 = 0, by0 = 0, bw0 = s->w, bh0 = tb_h;
	tb_rect(s->w, s->h, &bx0, &by0, &bw0, &bh0);
	int y = by0;
	(void)bx0;
	(void)bw0;
	gui_shadow_full(s, 0, y - 3, s->w, tb_h + 6, 3, 0, 70);
	/* the glass, then a dark tint so the bar reads as a bar and not as wallpaper */
	if (backdrop_build(s, 0, y, s->w, tb_h))
		gui_upsample_bilinear(s, &bd, 0, y, s->w, tb_h);
	else
		gui_fill_rect(s, 0, y, s->w, tb_h, 0x1A2431u);
	/* The bar is the theme's own band: Luna's blue gradient, top edge lighter than the bottom,
	 * painted solid so it reads as a raised strip and not as wallpaper seen through glass. The
	 * colour is data (taskbar_top/taskbar_bottom), so a theme switch moves the bar with it. */
	/* The bar, scanline by scanline. Luna carries the target's own ramp (theme.h), so the lit
	 * line, the slow fall and the hard step down at row 15 are all there because they were
	 * measured, not because a gradient happens to land near them. */
	for (int gy = 0; gy < tb_h; gy++)
		gui_blend_rect(s, 0, y + gy, s->w, 1,
			       ramp_row(t->bar_ramp, t->bar_ramp_n, gy, tb_h,
					t->taskbar_top, t->taskbar_bottom), 255);

	int ty = y + uu(4), th = uu(21);   /* the target's: 21 units high, 4 up */

	/* the start orb: a glossy blue ball, brighter at the top, with the label beside it */
	if (start_label[0]) {
		/* The target's start button: a dark navy pill flush with the screen's left edge,
		 * rounded on its right only, with a glossy band across its upper third, the flag at
		 * x 10 and the italic label beside it. The fill runs from (40,80,115) under the gloss
		 * down to (4,32,69), which is what the measured column says. */
		int sw = start_button_width();
		int bh = tb_h;
		int ox = 0, oy = y;
		gui_round_rect(s, ox, oy, sw, bh, 8, 0x285073u, 0x042045u, 255,
			       GUI_CORNER_TR | GUI_CORNER_BR);
		/* the gloss: the upper third, lighter, fading into the fill */
		gui_round_rect(s, ox + 1, oy + 1, sw - 2, bh / 3, 7, 0x7FA6C4u, 0x3F6C8Eu, 110,
			       GUI_CORNER_TR);
		/* the light catch along its very top, and the dark line under the pill */
		gui_blend_rect(s, ox + 4, oy + 1, sw - 10, 1, 0xCFE2F0u, 120);
		gui_blend_rect(s, ox + 3, oy + bh - 1, sw - 8, 1, 0x000000u, 90);
		/* its right edge, as measured: 1 px of near-black, then the bright line that runs the
		 * button's whole height and separates it from the bar */
		gui_blend_rect(s, ox + sw - 4, oy + 2, 1, bh - 4, 0x01234Fu, 255);
		gui_blend_rect(s, ox + sw - 2, oy + 2, 1, bh - 4, 0x5788AAu, 255);
		/* the Hearth mark, 16 px, six px of pill to its left and the label after it */
		mark_draw_spark(s, ox + 6, oy + (bh - 16) / 2, 16);
		int n = text_len(start_label);
		int lx = ox + 6 + 16 + 6;
		int ly = y + (tb_h - font_bold_italic.line_height) / 2;
		fnt_draw(s, &font_bold_italic, lx + 1, ly + 1, start_label, (size_t)n, 0x02101Fu);
		fnt_draw(s, &font_bold_italic, lx, ly, start_label, (size_t)n, t->start_text);
	}

	/* one button per window: the icon, then the title, lit when the window has the keyboard */
	unsigned slot = 0;
	for (unsigned i = 0; i < count; i++) {
		if (windows[i].overlay)
			continue;
		int bx = 0, bw = 0;
		if (!task_button_rect(s->w, slot, &bx, &bw))
			break;
		slot++;
		bool lit = (int)i == focus;
		bool hov = cur_on && cur_x >= bx && cur_x < bx + bw && cur_y >= ty &&
			   cur_y < ty + th;
		/* Luna's task button: a blue face lifted off the bar with a light line along its top
		 * and a dark one under it. The focused window's button is the pressed one, and that
		 * turns the two lines over - dark on top, light at the bottom - and sinks the face. */
		/* The face is Luna's, not a mix of the bar's own colours: on a real XP Luna desktop
		 * a task button is a mid blue (#3C81F3) with a lit band along its top and a darker
		 * foot, and that contrast against the bar is what lifts it off. Measured off the
		 * XP Luna capture named in the worklog; a pressed button is the deeper blue. */
		uint32_t face_hi = 0x4A8BF5u;
		uint32_t face_lo = 0x2F6BE0u;
		if (hov && !lit) {
			face_hi = 0x63A0F8u;
			face_lo = 0x3C7DEFu;
		}
		if (lit) {
			face_hi = 0x2B5FC8u;
			face_lo = 0x3F79DEu;
		}
		gui_round_rect(s, bx, ty, bw, th, 3, face_hi, face_lo, 255, GUI_CORNER_ALL);
		gui_blend_rect(s, bx + 2, ty, bw - 4, 1, lit ? 0x000000u : 0xFFFFFFu, lit ? 120u : 170u);
		gui_blend_rect(s, bx + 2, ty + th - 1, bw - 4, 1, lit ? 0xFFFFFFu : 0x000000u, 90);
		/* The Hearth spark stands where the orange square used to: a window's own icon when it
		 * has one, the shell's mark when it has not. */
		const struct image *ic = windows[i].icon;
		int tx0 = bx + WM_PAD;
		if (ic) {
			gui_blit_image(s, ic, tx0, ty + (th - WM_ICON) / 2, WM_ICON, WM_ICON);
			tx0 += WM_ICON + 6;
		} else {
			mark_draw_spark(s, tx0, ty + (th - 16) / 2, 16);
			tx0 += 16 + 6;
		}
		int n = text_len(windows[i].title);
		size_t fit = fnt_len_fit(&font_ui, windows[i].title, (size_t)n, bw - (tx0 - bx) - 6);
		int tty = ty + (th - font_ui.line_height) / 2;
		/* Luna writes the title in white on that blue, pressed or not */
		fnt_draw(s, &font_ui, tx0 + 1, tty + 1, windows[i].title, fit, 0x123A78u);
		fnt_draw(s, &font_ui, tx0, tty, windows[i].title, fit, 0xFFFFFFu);
	}

	/* The clock and the notification area share the field at the right end of the bar. The field
	 * is drawn when it holds anything at all: with no clock text and no icons there is nothing to
	 * put in it, and an empty field would just be a dark band on the bar. */
	int clock_n = text_len(clock_text);
	int clock_tw = clock_text[0] ? fnt_width(&font_ui, clock_text, (size_t)clock_n) : 0;
	int icons_w = wm_tray_width();
	if (clock_text[0] || icons_w) {
		int n = clock_n;
		int tw = clock_tw;
		int cx = s->w - tw - WM_PAD - 4;
		int cy2 = ty + (th - font_ui.line_height) / 2;
		/* The tray is a darker field set into the bar, with its own ramp - it keeps the lit
		 * line along the top and falls away faster than the bar - and a 1 px lighter divider
		 * down its left edge. The clock sits inside it, right-aligned. */
		int px = cx - WM_PAD;
		if (icons_w)
			px = s->w - tw - 3 * WM_PAD - icons_w;
		int pw = s->w - px - 2;
		if (pw > 20) {
			for (int gy = 0; gy < tb_h; gy++)
				gui_blend_rect(s, px, y + gy, pw, 1,
					       ramp_row(t->tray_ramp, t->tray_ramp_n, gy, tb_h,
							t->tray, t->taskbar_bottom), 255);
			gui_blend_rect(s, px, y, 1, tb_h, 0xBFD4E8u, 90);
		}
		(void)ty;
		(void)th;
		/* the icons, left to right in the order they were registered, each 16 units with 2
		 * units between them, inset 4 units from the field's left edge */
		int ix = px + uu(4);
		int iy = y + (tb_h - tray_icon_w()) / 2;
		for (unsigned k = 0; k < WM_TRAY_MAX; k++) {
			if (!tray[k].live)
				continue;
			if (tray[k].icon)
				gui_blit_image(s, tray[k].icon, ix, iy, tray_icon_w(), tray_icon_w());
			else
				mark_draw_spark(s, ix, iy, tray_icon_w());
			ix += tray_icon_w() + uu(2);
		}
		if (clock_text[0]) {
			fnt_draw(s, &font_ui, cx + 1, cy2 + 1, clock_text, (size_t)n, 0x0A1118u);
			fnt_draw(s, &font_ui, cx, cy2, clock_text, (size_t)n, 0xFFFFFFu);
		}
	}
	/* The bar holds the start button, the task buttons, the tray and the clock, and nothing
	 * else: a status line across the middle of it is not something this desktop has. What the
	 * shell reports still reaches the screen - in the shell's own window and in the side panel's
	 * Status card - but the bar is not a message area. */
}

/* ---------- the pointer ---------- */

static bool prev_left;
static int drag_id;             /* the window being dragged, or 0 */
static int drag_dx, drag_dy;    /* where inside its title bar the drag started */
/* Dragging the bar itself, when it is unlocked: XP lets the bar be dragged to another edge, and
 * its inner edge dragged to change its thickness. While it is locked neither happens. */
enum { TB_GRAB_NONE = 0, TB_GRAB_EDGE, TB_GRAB_BAR };
static int tb_grab;

static void (*close_hook)(int win);
/* The window the message is for comes with it: the owner alone cannot tell two windows of the
 * same program apart, and a message delivered to the wrong window looks like the program ignoring
 * the person who clicked. */
static void (*message_hook)(uint32_t owner, int win, uint32_t msg, uint64_t wparam, uint64_t lparam);
static void (*start_hook)(void);
static void (*context_hook)(int x, int y);

void wm_cursor_show(bool on)
{
	cur_on = on;
}

bool wm_cursor_at(int *x, int *y)
{
	if (!cur_on)
		return false;
	if (x)
		*x = cur_x;
	if (y)
		*y = cur_y;
	return true;
}

/* The bar's state, as the shell and the settings will drive it. The dock is one of the four
 * edges, the thickness is clamped to the target's own row at the floor and to half the screen at
 * the ceiling so a drag cannot squeeze the desktop out of existence, and the lock decides whether
 * a drag moves the bar at all. */
void wm_taskbar_rect(int *x, int *y, int *w, int *h)
{
	int bx = 0, by = 0, bw = 0, bh = 0;
	tb_rect(screen_w, screen_h, &bx, &by, &bw, &bh);
	if (x) *x = bx;
	if (y) *y = by;
	if (w) *w = bw;
	if (h) *h = bh;
}

/* The desktop's own area: the screen with the bar's rectangle taken out of it, whichever edge
 * the bar is on. Everything that lays out a window or paints the desktop asks this rather than
 * subtracting a height, so a bar on a side cannot leave a window underneath it. */
void wm_work_area(int *x, int *y, int *w, int *h)
{
	int bx = 0, by = 0, bw = 0, bh = 0;
	tb_rect(screen_w, screen_h, &bx, &by, &bw, &bh);
	int wx = 0, wy = 0, ww = screen_w, wh = screen_h;
	if (bw == screen_w) {                  /* a horizontal bar: on the top or the bottom edge */
		if (by == 0)
			wy = bh;
		wh -= bh;
	} else if (bh == screen_h) {           /* a vertical bar: on the left or the right edge */
		if (bx == 0)
			wx = bw;
		ww -= bw;
	}
	if (x) *x = wx;
	if (y) *y = wy;
	if (w) *w = ww;
	if (h) *h = wh;
}

int wm_taskbar_dock(void)
{
	return (int)tb.dock;
}

/* A maximized window is as big as the work area, so moving the bar or changing its thickness
 * has to put it back: otherwise a maximized window keeps the size it had for the old edge. */
void wm_taskbar_reflow(void)
{
	int ax = 0, ay = 0, aw = 0, ah = 0;
	wm_work_area(&ax, &ay, &aw, &ah);
	for (unsigned i = 0; i < count; i++) {
		struct wm_window *w = &windows[i];
		if (!w->used || w->overlay)
			continue;
		if (w->maximized) {
			w->x = ax;
			w->y = ay;
			w->w = aw;
			w->h = ah;
			continue;
		}
		/* A window that was inside the old work area can be outside the new one: with the bar
		 * docked left, a window at x = 0 has its first characters under the bar. So the window
		 * goes back inside - shrunk only when it is bigger than the area it now has, and moved
		 * rather than resized otherwise, which is what a person expects of a window they did
		 * not resize. */
		if (w->w > aw)
			w->w = aw;
		if (w->h > ah)
			w->h = ah;
		if (w->x < ax)
			w->x = ax;
		if (w->y < ay)
			w->y = ay;
		if (w->x + w->w > ax + aw)
			w->x = ax + aw - w->w;
		if (w->y + w->h > ay + ah)
			w->y = ay + ah - w->h;
	}
}

void wm_taskbar_set_dock(int dock)
{
	if (dock < TB_DOCK_BOTTOM || dock > TB_DOCK_RIGHT)
		return;
	tb.dock = (unsigned)dock;
	wm_taskbar_reflow();
}

bool wm_taskbar_locked(void)
{
	return tb.locked;
}

void wm_taskbar_set_locked(bool locked)
{
	tb.locked = locked;
}

int wm_taskbar_thickness(void)
{
	return tb.thickness;
}

void wm_taskbar_set_thickness(int px)
{
	int floor = WM_TASKBAR_H * screen_h / 768;   /* one row of the target's bar */
	if (floor < 21)
		floor = 21;
	int ceil = screen_h / 2;
	if (px < floor)
		px = floor;
	if (px > ceil)
		px = ceil;
	tb.thickness = px;
	tb_h = px;
	wm_taskbar_reflow();
}

bool wm_task_button_rect(unsigned i, int *x, int *w)
{
	if (!x || !w)
		return false;
	return task_button_rect(screen_w, i, x, w);
}

bool wm_dragging(void)
{
	return drag_id != 0;
}

void wm_set_no_buttons(struct wm_window *w, bool on)
{
	if (w)
		w->no_buttons = on;
}

void wm_set_overlay(struct wm_window *w, bool on)
{
	if (!w)
		return;
	w->overlay = on;
	if (on)
		wm_raise(w->id);
}

bool wm_overlay_open(void)
{
	for (unsigned i = 0; i < count; i++)
		if (windows[i].overlay)
			return true;
	return false;
}

void wm_set_overlay_dismiss(void (*fn)(void))
{
	overlay_dismiss = fn;
}

void wm_focus_window(int id)
{
	for (unsigned i = 0; i < count; i++)
		if (windows[i].id == id) {
			focus = (int)i;
			return;
		}
}

void wm_set_chromeless(struct wm_window *w, bool on)
{
	if (w)
		w->chromeless = on;
}

void wm_set_close_hook(void (*fn)(int win))
{
	close_hook = fn;
}

void wm_set_message_hook(void (*fn)(uint32_t owner, int win, uint32_t msg, uint64_t wparam,
			     uint64_t lparam))
{
	message_hook = fn;
}

void wm_set_context_hook(void (*fn)(int x, int y))
{
	context_hook = fn;
}

void wm_set_start_hook(void (*fn)(void))
{
	start_hook = fn;
}

/* The title bar's rectangle, and the close box's, in screen coordinates. */
static void title_rect(const struct wm_window *w, int *x, int *y, int *cw, int *ch)
{
	*x = w->x + WM_BORDER;
	*y = w->y + WM_BORDER;
	*cw = w->w - 2 * WM_BORDER;
	*ch = WM_TITLE_H;
}

static void close_rect(const struct wm_window *w, int *x, int *y, int *cw, int *ch)
{
	cap_button_rect(w->x, w->y, w->w, WM_CAP_CLOSE, x, y, cw, ch);
}

static bool inside(int px, int py, int x, int y, int w, int h)
{
	return px >= x && px < x + w && py >= y && py < y + h;
}

/* Moving the pointer: a drag moves the window it started on, and never lets it leave the
 * screen far enough to lose its title bar. */
void wm_mouse_move(int x, int y)
{
	if (x < 0)
		x = 0;
	if (x > screen_w - 1)
		x = screen_w - 1;
	if (y < 0)
		y = 0;
	if (y > screen_h - 1)
		y = screen_h - 1;
	cur_x = x;
	cur_y = y;
	if (tb_grab == TB_GRAB_EDGE && !tb.locked) {
		int t;
		switch (tb.dock) {
		case TB_DOCK_TOP: t = y; break;
		case TB_DOCK_LEFT: t = x; break;
		case TB_DOCK_RIGHT: t = screen_w - x; break;
		default: t = screen_h - y; break;
		}
		wm_taskbar_set_thickness(t);
		return;
	}
	/* which caption button is under the pointer, for the hover state */
	{
		cap_hover_win = 0;
		cap_hover_idx = -1;
		struct wm_window *hw = wm_hit(x, y);
		if (hw && focus >= 0 && hw->id == windows[focus].id) {
			for (int i = 0; i < WM_CAP_COUNT; i++) {
				int bx, by, bw, bh;
				cap_button_rect(hw->x, hw->y, hw->w, i, &bx, &by, &bw, &bh);
				if (inside(x, y, bx, by, bw, bh)) {
					cap_hover_win = hw->id;
					cap_hover_idx = i;
					break;
				}
			}
		}
	}
	if (!drag_id)
		return;
	struct wm_window *w = wm_find(drag_id);
	if (!w) {
		drag_id = 0;
		return;
	}
	int nx = x - drag_dx, ny = y - drag_dy;
	if (nx < -w->w + 40)
		nx = -w->w + 40;
	if (nx > screen_w - 40)
		nx = screen_w - 40;
	if (ny < 0)
		ny = 0;
	int dax = 0, day = 0, daw = 0, dah = 0;
	wm_work_area(&dax, &day, &daw, &dah);
	(void)dax;
	(void)daw;
	if (ny < day)
		ny = day;
	if (ny > day + dah - WM_TITLE_H)
		ny = day + dah - WM_TITLE_H;
	w->x = nx;
	w->y = ny;
}

/*
 * A click. Pressing the left button focuses the window under it, starts a drag when the press
 * was on a title bar, and closes the window when it was on the close box. The taskbar is hit
 * tested first, so a button there is never mistaken for a window underneath it.
 */
void wm_mouse_buttons(int x, int y, bool left, bool right)
{
	static bool prev_right;
	bool rpressed = right && !prev_right;
	prev_right = right;
	if (rpressed) {
		wm_mouse_move(x, y);
		if (context_hook)
			context_hook(x, y);
		return;
	}
	wm_mouse_move(x, y);
	bool pressed = left && !prev_left;
	bool released = !left && prev_left;
	prev_left = left;
	if (released) {
		if (tb_grab == TB_GRAB_BAR && !tb.locked) {
			int dl = x, dr = screen_w - x, dt = y, db = screen_h - y;
			int d = dl, dock = TB_DOCK_LEFT;
			if (dr < d) { d = dr; dock = TB_DOCK_RIGHT; }
			if (dt < d) { d = dt; dock = TB_DOCK_TOP; }
			if (db < d) { d = db; dock = TB_DOCK_BOTTOM; }
			wm_taskbar_set_dock(dock);
		}
		tb_grab = TB_GRAB_NONE;
		drag_id = 0;
		return;
	}
	if (!pressed)
		return;

	/* A menu the shell owns closes on a click anywhere outside it, and that click is spent on
	 * closing it: Windows does the same, so a stray click cannot also press what is underneath. */
	if (overlay_dismiss && wm_overlay_open()) {
		struct wm_window *under = wm_hit(x, y);
		if (!under || !under->overlay) {
			overlay_dismiss();
			return;
		}
	}

	int bar_x = 0, bar_y = 0, bar_w = 0, bar_h = 0;
	tb_rect(screen_w, screen_h, &bar_x, &bar_y, &bar_w, &bar_h);
	if (inside(x, y, bar_x, bar_y, bar_w, bar_h)) {
		int sw = start_button_width();
		int sx = 0, sy = 0, srw = 0, srh = 0;
		tb_start_rect(screen_w, screen_h, &sx, &sy, &srw, &srh);
		if (sw && inside(x, y, sx, sy, srw, srh)) {
			if (start_hook)
				start_hook();
			return;
		}
		unsigned slot = 0;
		for (unsigned i = 0; i < count; i++) {
			if (windows[i].overlay)
				continue;
			int tx = 0, ty = 0, tw = 0, th = 0;
			if (!tb_task_rect(screen_w, screen_h, slot, &tx, &ty, &tw, &th))
				break;
			slot++;
			if (inside(x, y, tx, ty, tw, th)) {
				wm_raise(windows[i].id);
				return;
			}
		}
		/* the bar's own drag: the inner edge changes its thickness, anywhere else moves it to
		 * another edge when the button comes up - and neither happens while it is locked */
		if (!tb.locked) {
			int inner;
			switch (tb.dock) {
			case TB_DOCK_TOP: inner = (bar_y + bar_h) - y; break;
			case TB_DOCK_LEFT: inner = (bar_x + bar_w) - x; break;
			case TB_DOCK_RIGHT: inner = x - bar_x; break;
			default: inner = y - bar_y; break;
			}
			tb_grab = (inner >= 0 && inner < uu(6)) ? TB_GRAB_EDGE : TB_GRAB_BAR;
		}
		return;
	}

	struct wm_window *w = wm_hit(x, y);
	if (!w)
		return;
	int wid = w->id;
	wm_raise(wid);
	/* wm_raise() moves the array to put the raised window on top, so the pointer wm_hit()
	 * returned is stale from here on: it may now address a different window, and a click on a
	 * title bar was hit testing the wrong rectangle - which is why a drag did nothing and a
	 * close box could close the wrong window. The window is looked up again by id. */
	w = wm_find(wid);
	if (!w)
		return;
	int cx, cy, cw, ch;
	close_rect(w, &cx, &cy, &cw, &ch);
	/* A chromeless window - a menu - has no title bar and no caption buttons. Without this
	 * guard the top WM_TITLE_H of a menu was treated as a title bar, so a click on its first
	 * row started a drag and did nothing: the row was unreachable for a person too. */
	if (!w->chromeless && inside(x, y, cx, cy, cw, ch)) {
		int id = w->id;
		wm_close(id);
		if (close_hook)
			close_hook(id);
		drag_id = 0;
		return;
	}
	/* the minimise button: the same thing the task button does, the one gesture the manager
	 * can honour without a taskbar model of its own */
	{
		int bx, by, bw, bh;
		cap_button_rect(w->x, w->y, w->w, WM_CAP_MIN, &bx, &by, &bw, &bh);
		if (!w->chromeless && inside(x, y, bx, by, bw, bh)) {
			int id = w->id;
			wm_close(id);
			if (close_hook)
				close_hook(id);
			drag_id = 0;
			return;
		}
	}
	/* the maximise button: a toggle, so the same click that fills the desktop puts the window
	 * back where it was */
	{
		int bx, by, bw, bh;
		cap_button_rect(w->x, w->y, w->w, WM_CAP_MAX, &bx, &by, &bw, &bh);
		if (!w->chromeless && inside(x, y, bx, by, bw, bh)) {
			wm_toggle_maximize(w);
			return;
		}
	}
	int tx, ty, tw, th;
	title_rect(w, &tx, &ty, &tw, &th);
	if (!w->chromeless && inside(x, y, tx, ty, tw, th)) {
		drag_id = w->id;
		drag_dx = x - w->x;
		drag_dy = y - w->y;
		return;
	}
	int bx, by, bw2, bh;
	wm_content_rect(w, &bx, &by, &bw2, &bh);
	if (!inside(x, y, bx, by, bw2, bh))
		return;
	if (scrollbar_click(w, x, y))
		return;
	/* A window that belongs to a program gets the click as a message: that is the only way a
	 * program's own GetMessageW loop ever sees one. */
	if (w->owner && message_hook)
		message_hook(w->owner, w->id, WM_MSG_LBUTTONDOWN, 0,
			     ((uint64_t)(uint32_t)(y - by) << 16) | (uint32_t)(x - bx));
	if (w->click)
		w->click(w->click_ctx, x - bx, y - by);
}

/*
 * The cursor: an arrow drawn from a mask, white with a black outline so it reads on a light
 * window and on a dark photograph alike. The desktop redraws the frame under it, so there is
 * no save-under buffer to keep in step with the drawing code.
 */
static const char *const arrow[] = {
	"X          ", "XX         ", "X.X        ", "X..X       ", "X...X      ",
	"X....X     ", "X.....X    ", "X......X   ", "X.......X  ", "X........X ",
	"X.....XXXXX", "X..X..X    ", "X.X X..X   ", "XX  X..X   ", "X    X..X  ",
	"     X..X  ", "      XX   ",
};

static void draw_cursor(struct surface *s)
{
	if (!cur_on)
		return;
	const int rows = (int)(sizeof(arrow) / sizeof(arrow[0]));
	for (int r = 0; r < rows; r++) {
		const char *line = arrow[r];
		for (int c = 0; line[c]; c++) {
			if (line[c] == ' ')
				continue;
			int px = cur_x + c, py = cur_y + r;
			if (px < 0 || py < 0 || px >= s->w || py >= s->h)
				continue;
			uint32_t colour = line[c] == 'X' ? 0x000000u : 0xFFFFFFu;
			gui_pixel(s, px, py, colour);
		}
	}
}

/*
 * The watermark on the wallpaper: the mark, mid-flutter, drawn straight onto the wallpaper rather
 * than blitted from a picture. Drawing it is what makes it a watermark: the square PNGs in
 * media/mark are the mark on a plate of its own colour, so blitting one would put a blue square on
 * the photograph, and the desktop's decode pool and blit box are sized for a 96 px logo besides.
 * The ink is mixed from the wallpaper under the mark, so it reads on all three themes: the cloth
 * and its band are the wallpaper a little lighter, and the word is the wallpaper itself, knocked
 * out of the band. It sits in the middle of the free desktop - clear of the Start menu, of any
 * icon and of the version label in the bottom-right corner - and it flutters, because its size is
 * always above MARK_WAVE_MIN. */
#define WM_MARK_MIN 96
#define WM_MARK_MAX 224

static uint32_t surface_pixel(const struct surface *s, int x, int y)
{
	if (!s || !s->px || x < 0 || y < 0 || x >= s->w || y >= s->h)
		return 0;
	return s->px[(size_t)y * (size_t)s->pitch + (size_t)x];
}

bool wm_desktop_mark_rect(int screen_w_, int screen_h_, int *x, int *y, int *size)
{
	int work_w = screen_w_ - (screen_w_ >= WM_SIDEBAR_MIN_SCREEN ? WM_SIDEBAR_W + 8 : 0);
	int mbx = 0, mby = 0, mbw = 0, mbh = 0;
	tb_rect(screen_w_, screen_h_, &mbx, &mby, &mbw, &mbh);
	(void)mbx;
	(void)mby;
	(void)mbw;
	int work_h = screen_h_ - mbh;
	if (work_w < 240 || work_h < 240)
		return false;                 /* a small screen keeps its wallpaper plain */
	int s = (work_w < work_h ? work_w : work_h) / 4;
	if (s < WM_MARK_MIN)
		s = WM_MARK_MIN;
	if (s > WM_MARK_MAX)
		s = WM_MARK_MAX;
	if (x)
		*x = (work_w - s) / 2;
	if (y)
		*y = (work_h - s) / 2;
	if (size)
		*size = s;
	return true;
}

static void draw_desktop_mark(struct surface *s)
{
	int x = 0, y = 0, size = 0;
	if (!wm_desktop_mark_rect(s->w, s->h, &x, &y, &size))
		return;
	/* The wallpaper under the middle of the mark decides the ink, so a new theme's photograph
	 * needs no second table of colours: toward white on a dark field, toward black on a light
	 * one, which is what keeps the mark visible on the blue Ember gradient and on the pale sky
	 * of the Graphite photograph alike. The word is the wallpaper itself, knocked out of the
	 * band, so the letters read as a cut in the cloth rather than as paint on it. */
	uint32_t base = surface_pixel(s, x + size / 2, y + size / 2);
	unsigned lum = (((base >> 16) & 0xFF) * 77 + ((base >> 8) & 0xFF) * 150 +
			(base & 0xFF) * 29) >> 8;
	uint32_t away = lum > 128 ? 0x000000u : 0xFFFFFFu;
	struct mark_ink ink;
	ink.dark = gui_mix(base, away, 40, 255);
	ink.light = gui_mix(base, away, 90, 255);
	ink.band = gui_mix(base, away, 62, 255);
	ink.pole = gui_mix(base, away, 50, 255);
	ink.letter = base;
	mark_draw_wave(s, x, y, size, &ink);
}

int wm_taskbar_height(void)
{
	int h = wm_screen_height();
	if (h <= 0)
		return tb_h;
	int bh = (h * 29 + 300) / 600;          /* round(h * 29 / 600) */
	return bh < 24 ? 24 : bh;
}

void wm_render(struct surface *screen)
{
	if (!screen)
		return;
	/* the table is the source of truth for the bar's thickness: a boot-time thickness was being
	 * overwritten here on every frame, which is why a double-thickness build drew a normal bar */
	tb_h = tb.thickness > 0 ? tb.thickness : wm_taskbar_height();
	const struct gui_theme *t = theme_current();
	gui_fill(screen, t->desktop);
	int wax = 0, way = 0, waw = 0, wah = 0;
	wm_work_area(&wax, &way, &waw, &wah);
	int body_h = wah;
	if (wallpaper && body_h > 0)
		gui_blit_stretch(screen, wallpaper, wax, way, waw, body_h);
	draw_desktop_mark(screen);
	/* The version label over the desktop's bottom right corner, the way an old game's frame
	 * counter sat there: the mark, then the public version in the bitmap face, all caps, with a
	 * hard shadow so it reads over any wallpaper. */
	{
		const char *label = emberix_version_label();
		int scale = 2;
		int lw = mark_label_width(scale, label);
		int lh = 16 * scale;
		/* it sits in the free desktop, not under the sidebar when there is one */
		int right = screen->w - 14;
		if (wm_sidebar_width() > 0)
			right -= wm_sidebar_width() + 8;
		int lx = right - lw;
		int sax = 0, say = 0, saw = 0, sah = 0;
		wm_work_area(&sax, &say, &saw, &sah);
		(void)sax;
		(void)saw;
		int ly = say + sah - lh - 12;
		mark_draw(screen, lx - 22, ly + (lh - 16) / 2, 16, &mark_ink_dark);
		mark_label(screen, lx, ly, scale, label, 0xFFFFFFu, 0x101820u);
	}
	for (unsigned i = 0; i < count; i++)
		if (!windows[i].overlay)
			draw_window(screen, &windows[i], (int)i == focus, t);
	draw_sidebar(screen, t);
	draw_taskbar(screen, t);
	/* a menu the shell owns is drawn last, above the bar it belongs to */
	for (unsigned i = 0; i < count; i++)
		if (windows[i].overlay)
			draw_window(screen, &windows[i], 0, t);
	draw_cursor(screen);
}

