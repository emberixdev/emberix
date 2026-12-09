/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The window manager: a list of windows, a z-order, and one function that draws them.
 *
 * It is deliberately small. A window holds lines of text, a title, a position and an owner
 * (the kernel itself, or a Cup's id). Anything that wants to draw pixels can ask for the
 * window's content rectangle and use the surface it is given, and everything is clipped to
 * that rectangle, so a window cannot paint over its neighbours or off the screen.
 *
 * Pure state plus one render function: the test suite opens windows, writes text, checks the
 * wrapping and the scroll, checks that a window at the edge of the screen stays inside it,
 * checks the z-order, and reads back pixels to confirm what got drawn where.
 */
#ifndef GUI_WM_H
#define GUI_WM_H

#include "surface.h"

#define WM_MAX_WINDOWS 8
#define WM_TITLE_H     26   /* the title bar, inside the border: XP proportions */
#define WM_TOP_BAR     0    /* kept for window-placement offsets: there is no top bar */
#define WM_TASKBAR_H   37   /* the taskbar at 768: round(768 * 29 / 600), the target's
                             * 29 px of 600. wm_taskbar_height() is what drawing and hit
                             * testing use, so another screen height moves the bar with it. */
#define WM_BORDER      3    /* the window frame's thickness: XP's blue edge */
#define WM_PAD         8   /* inner padding: text never sits against the frame */
/* The two window messages the desktop posts to a program that owns a window. */
#define WM_MSG_LBUTTONDOWN 0x0201u
#define WM_MSG_LBUTTONUP   0x0202u
#define WM_LINE_H      20   /* the content font's line height: 16 px of glyph, 4 of leading */
#define WM_ICON        16   /* the small picture a content line can carry */
#define WM_BTN_ROW     30   /* a dialog's button row */
#define WM_SCROLL_W    8    /* the scrollbar's width: a thin indicator, not a slab */
#define WM_MAX_LINES   512
#define WM_MENU_FOOT   18   /* the strip at the bottom of a menu, for its footer line */
#define WM_LINE_PLAIN  0
#define WM_LINE_INPUT  1   /* an echo of what the user typed: drawn in the accent colour */
#define WM_MAX_COLS    78
#define WM_TITLE_MAX   40

struct wm_window {
	bool used;
	int id;
	uint32_t owner;             /* 0 = the kernel's own window, else a Cup id */
	char title[WM_TITLE_MAX + 1];
	int x, y, w, h;
	/* A maximised window fills the desktop below the taskbar; these are the numbers to put it
	 * back where it was, so maximise is a toggle and never loses the window's place. */
	bool maximized;
	int rx, ry, rw, rh;
	bool dialog;                /* draws with the dialog frame and takes focus on open */
	/* A menu: no frame, no title bar and no caption buttons. Just a rounded pane of glass with
	 * a shadow and a footer strip, which is what a start menu is. */
	bool chromeless;
	/* A menu owned by the shell: not a window the user opened, so no taskbar button, no entry
	 * in the window list, no frame, never takes the keyboard focus, and drawn after every
	 * other window so nothing can be drawn on top of it. */
	bool overlay;
	bool no_buttons;            /* a dialog that draws its own rows instead of an OK button */
	uint32_t client_bg;         /* the colour behind the content, or 0 for the theme's window_bg */
	char line[WM_MAX_LINES][WM_MAX_COLS + 1];
	const struct image *line_icon[WM_MAX_LINES];   /* a row's small picture, or NULL */
	/* What a row is, so the renderer can draw it differently: an input line - what the user
	 * typed - takes the accent colour, everything the program printed takes the text colour. */
	uint8_t line_kind[WM_MAX_LINES];
	uint8_t pending_kind;       /* the kind the line being written will have */
	unsigned lines;             /* lines that hold text, including the one being typed */
	unsigned first;             /* the first visible line */
	unsigned col;               /* cursor position in the last line */
	bool typing;                /* a line is in progress */
	const struct image *image;  /* drawn inside the content area, under the text */
	const struct image *icon;   /* the small picture in the title bar and on the taskbar */
	/* A program that draws its own content (the games): called with the content rect,
	 * after the background and before the text lines, so a status line can sit on top. */
	void (*paint)(struct surface *s, void *ctx, int x, int y, int w, int h);
	void *paint_ctx;
	void (*click)(void *ctx, int cx, int cy);
	void *click_ctx;
	/* The animated rectangle: what is drawn while an animation runs. When anim is 0 the window
	 * is drawn at x, y, w, h and these fields hold the same numbers. */
	int ax, ay, aw, ah;
	unsigned anim;              /* 0 none, 1 opening, 2 closing */
	uint64_t anim_start, anim_ms;
	int fx, fy, fw, fh;         /* where the animation started */
	int tx, ty, tw, th;         /* where it ends: the window's own rectangle */
	bool closing;               /* leaves the list when its closing animation ends */
};

void wm_init(int screen_w, int screen_h);
/* The sidebar's width on this screen, 0 when the screen is too narrow for one. */
int wm_sidebar_width(void);
/* The bar's height for the current screen: Luna's 29 px of 600, scaled. */
int wm_taskbar_height(void);

/* The bar's geometry and state: where it is docked, how thick it is, whether it is locked, and
 * the rectangle it occupies on the screen. The dock is WM_TASKBAR_BOTTOM, _TOP, _LEFT or _RIGHT;
 * the thickness is clamped between one row of the target's bar and half the screen. */
enum {
	WM_TASKBAR_BOTTOM = 0,
	WM_TASKBAR_TOP = 1,
	WM_TASKBAR_LEFT = 2,
	WM_TASKBAR_RIGHT = 3
};
void wm_taskbar_rect(int *x, int *y, int *w, int *h);
/* The desktop with the bar's rectangle taken out of it. Windows, the wallpaper, the sidebar and
 * the status line all lay out against this, so a docked bar never has anything drawn under it. */
void wm_work_area(int *x, int *y, int *w, int *h);
int wm_taskbar_dock(void);
void wm_taskbar_set_dock(int dock);
bool wm_taskbar_locked(void);
void wm_taskbar_set_locked(bool locked);
int wm_taskbar_thickness(void);
void wm_taskbar_set_thickness(int px);
/* put every maximized window back to the work area, after the bar moved or changed thickness */
void wm_taskbar_reflow(void);

/* The bar's settings are keys in the store, under `Software\Emberix\Taskbar`: Dock (0 bottom,
 * 1 top, 2 left, 3 right), Thickness in pixels, and Locked as 0 or 1. wm_registry_boot() loads the
 * store at startup and puts the bar where it says, wm_apply_registry() does the putting (so a key
 * set at run time moves the bar at once), and wm_save_registry() records the bar as it stands. */
#define WM_REG_TASKBAR "Software\\Emberix\\Taskbar"
void wm_registry_boot(void);
/* the explicit act: a hive on a data volume that has none; the path it wrote, or why it did not */
bool wm_registry_init_volume(char *out, size_t cap);
void wm_apply_registry(void);
void wm_save_registry(void);

/* The notification area. Any program can put an icon in the tray and take it out again; the tray is
 * laid out from what it holds, so adding one widens it and removing one closes the gap rather than
 * leaving a hole. The clock is pinned to the right edge and is not one of the icons.
 *
 * wm_tray_add() returns a handle above zero, or 0 when the tray is full (WM_TRAY_MAX).
 * wm_tray_remove() takes that handle; it is false for a handle that is not in the tray, so a
 * program that removes twice cannot take out somebody else's icon. */
#define WM_TRAY_MAX 8
int wm_tray_add(const struct image *icon, const char *tip);
bool wm_tray_remove(int id);
unsigned wm_tray_count(void);
int wm_tray_width(void);
int wm_screen_width(void);
int wm_screen_height(void);

struct wm_window *wm_open(const char *title, int x, int y, int w, int h, uint32_t owner,
			  bool dialog);
bool wm_close(int id);
void wm_close_owner(uint32_t owner);
struct wm_window *wm_find(int id);
struct wm_window *wm_owner_window(uint32_t owner);
unsigned wm_count(void);
struct wm_window *wm_at(unsigned z);        /* 0 = bottom of the z-order */
struct wm_window *wm_focused(void);
void wm_raise(int id);
void wm_focus_next(void);
void wm_set_title(struct wm_window *w, const char *title);
/* Maximise a window to the desktop (below the taskbar) or put it back where it was. */
void wm_toggle_maximize(struct wm_window *w);
bool wm_maximized(const struct wm_window *w);
/* Where a caption button is, in screen coordinates: 0 minimise, 1 maximise, 2 close. The
 * drawing, the hit test and anything that wants to point at one of them share this. */
bool wm_caption_rect(int id, int which, int *x, int *y, int *w, int *h);
void wm_set_image(struct wm_window *w, const struct image *img);
/* The small picture for this window: the title bar's left end and its taskbar button. NULL falls
 * back to the desktop's own mark. */
void wm_set_window_icon(struct wm_window *w, const struct image *img);
/* A click inside a window's content area: the app gets the point, in content coordinates. */
void wm_set_click(struct wm_window *w, void (*fn)(void *ctx, int cx, int cy), void *ctx);
void wm_set_paint(struct wm_window *w, void (*fn)(struct surface *, void *, int, int, int, int),
		  void *ctx);
/* The colour the frame paints behind the content: a light page sets its own, so the pad around
 * it does not read as a black border. */
void wm_set_client_bg(struct wm_window *w, uint32_t colour);
void wm_set_wallpaper(const struct image *img);
const struct image *wm_wallpaper(void);
/* The topmost window containing the point, or NULL. */
struct wm_window *wm_hit(int x, int y);

/* Text: write a whole line, or type one character at a time into the line in progress. */
void wm_write_line(struct wm_window *w, const char *text);
/* Mark the line now being written, and the lines that follow it until it changes, as an input
 * echo: the renderer draws those in the accent colour. */
void wm_set_line_kind(struct wm_window *w, uint8_t kind);
void wm_write(struct wm_window *w, const char *text, size_t len);
void wm_begin_line(struct wm_window *w);
void wm_putc(struct wm_window *w, char c);
void wm_backspace(struct wm_window *w);
void wm_end_line(struct wm_window *w);
void wm_clear(struct wm_window *w);
/* The small picture drawn at the left of the last line written (the file manager's rows). */
void wm_set_line_icon(struct wm_window *w, const struct image *img);
unsigned wm_visible_rows(const struct wm_window *w);
unsigned wm_content_cols(const struct wm_window *w);

/* What the desktop puts in the bars: the start button and its picture, the clock, the small
 * picture in every title bar, and the watermark on the desktop. */
void wm_set_start(const char *label, const struct image *icon);
void wm_set_clock(const char *text);
void wm_set_title_icon(const struct image *icon);
/* Where the watermark on the wallpaper goes: the mark, mid-flutter, in the middle of the free
 * desktop. False on a screen too small to carry one. The drawing and the tests share this box. */
bool wm_desktop_mark_rect(int screen_w, int screen_h, int *x, int *y, int *size);

/* What the shell asks the manager to draw in the two bars. */
void wm_set_status(const char *text);
const char *wm_status_text(void);
void wm_set_banner(const char *text);
/* The modifier keys that are down, shown in the sidebar's system card: "shift ctrl caps". */
void wm_set_mods(const char *text);
/* How fast the desktop is drawing, for the System card: under slow emulation this is the number
 * that explains "typing feels laggy". */
void wm_set_perf(const char *text);
/* The last raw scancode the keyboard delivered, shown in the sidebar's system card. */
void wm_set_key_debug(const char *text);

void wm_render(struct surface *screen);

/* ---------- the pointer ---------- */

/* The cursor: where it is, whether it is drawn, and what a click does. The desktop feeds these
 * from the PS/2 mouse; the tests feed them directly. */
void wm_cursor_show(bool on);
bool wm_cursor_at(int *x, int *y);
void wm_mouse_move(int x, int y);
void wm_mouse_buttons(int x, int y, bool left, bool right);
bool wm_dragging(void);
/* Where the i-th taskbar button is, in screen coordinates. False when there is no such button. */
bool wm_task_button_rect(unsigned i, int *x, int *w);
/* A menu is a dialog that fills its own body: no OK button, and every row is content. */
void wm_set_no_buttons(struct wm_window *w, bool on);
/* A menu's chrome: a rounded pane of glass, no title bar and no caption buttons. */
void wm_set_chromeless(struct wm_window *w, bool on);
void wm_set_overlay(struct wm_window *w, bool on);
/* True while an overlay is open: the shell uses it to close the menu on a click outside it. */
bool wm_overlay_open(void);
/* The dismiss hook the shell sets: called when a click lands outside the open overlay. */
void wm_set_overlay_dismiss(void (*fn)(void));
/* Point the keyboard at a window without changing the z-order: what a menu does when it opens
 * so the window the user was typing in keeps the keys. */
void wm_focus_window(int id);
/* The desktop's hook for a click on a window's close box, so the app behind it is forgotten. */
void wm_set_close_hook(void (*fn)(int win));
/* The desktop's hook for a right click, with where it happened. */
void wm_set_context_hook(void (*fn)(int x, int y));
/* A click inside a window owned by a program (owner != 0) becomes a window message. The window
 * manager keeps no knowledge of what an owner is; the desktop turns the id into a Cup. */
void wm_set_message_hook(void (*fn)(uint32_t owner, int win, uint32_t msg, uint64_t wparam,
			     uint64_t lparam));
/* The desktop's hook for a click on the start button. */
void wm_set_start_hook(void (*fn)(void));

/* Scrolling a window's text: by lines (negative is up), back to the last line, and whether it
 * is showing older text than its last line. */
void wm_scroll(struct wm_window *w, int delta);
/* The bar is there when the window holds more lines than it can show. Its rectangle is inside
 * the content area, at the right edge, and a click on it scrolls: the arrows a line, the track a
 * page, the thumb to that place. False when the window has nothing to scroll. */
bool wm_scrollbar_rect(const struct wm_window *w, int *x, int *y, int *bw, int *bh);
void wm_scroll_to(struct wm_window *w, unsigned first);
void wm_scroll_end(struct wm_window *w);
bool wm_scrolled(const struct wm_window *w);

/* The content rectangle of a window, in screen coordinates. */
void wm_content_rect(const struct wm_window *w, int *x, int *y, int *cw, int *ch);

/* ---------- the glass frame and the animations ---------- */

/* Aero glass: a window's frame ring and title bar are the wallpaper behind them, blurred, tinted
 * with the theme's frame colour, with a gloss band across the bar. The blur is made once into a
 * cached copy a third of the screen's size and rebuilt only when the wallpaper or the screen
 * changes, so a glass frame costs one scaled blit and no more than an opaque one. Off is the
 * classic opaque frame, and it is also the fallback when there is no wallpaper to blur. */
void wm_set_glass(bool on);
bool wm_glass(void);

/* Animations: a window opens by growing from a smaller frame and closes by shrinking back into
 * one. The manager never reads a clock; the desktop hands it the time with wm_tick(), which is
 * also what lets a test step an animation frame by frame. Off by default. */
void wm_set_animations(bool on);
bool wm_animations(void);
void wm_tick(uint64_t ms);
bool wm_animating(void);
/* Close through the closing animation: the window leaves the list when the animation ends. */
bool wm_close_animated(int id);
/* The rectangle a window is drawn at right now: its animated rectangle while an animation runs,
 * its own rectangle otherwise. */
void wm_draw_rect(const struct wm_window *w, int *x, int *y, int *w_out, int *h_out);

#endif
