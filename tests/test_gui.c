/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The drawing library and the window manager, on a buffer instead of a screen.
 *
 * Every check here reads pixels back out of the surface, so "it drew the window" means the
 * right pixels changed and the pixels outside it did not.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/gui/surface.h"
#include "../kernel/gui/mark.h"

#include <emberix/version.h>
#include "../kernel/gui/wm.h"
#include "../kernel/gui/theme.h"
#include "../kernel/gui/text.h"
#include "../kernel/gui/controls.h"
#include "harness.h"

/* The last line the kernel logged, from tests/hoststubs.c: a refusal has to say something. */
extern char host_log_last[];

#define W 320
#define H 200

static uint32_t *fb;
static struct surface screen;

static void reset(void)
{
	memset(fb, 0xAA, (size_t)W * H * 4);
	surf_init(&screen, fb, W, H, W);
}

static uint32_t at(int x, int y)
{
	return fb[(size_t)y * W + (size_t)x];
}

/* Colour parts, for the checks that care about a colour's character rather than its exact
 * value: glass is a blur of what is behind it, so "brighter", "bluer" and "not the desktop" are
 * the properties that can be asserted honestly. */
static int luma(uint32_t c)
{
	return (int)((((c >> 16) & 0xFF) * 30 + ((c >> 8) & 0xFF) * 59 + (c & 0xFF) * 11) / 100);
}

static int red_of(uint32_t c)
{
	return (int)((c >> 16) & 0xFF);
}

static int blue_of(uint32_t c)
{
	return (int)(c & 0xFF);
}

/* Pixels of exactly one colour in a rectangle: the mark a control draws, as opposed to the
 * face it draws it on. */
static int count_colour(int x0, int y0, int w, int h, uint32_t c)
{
	int n = 0;
	for (int py = y0; py < y0 + h; py++)
		for (int px = x0; px < x0 + w; px++)
			if (px >= 0 && px < W && py >= 0 && py < H && at(px, py) == c)
				n++;
	return n;
}

/* Pixels in a rectangle that are not the buffer's reset value: "did anything get drawn here". */
static int ink_in(int x0, int y0, int w, int h)
{
	int n = 0;
	for (int py = y0; py < y0 + h; py++)
		for (int px = x0; px < x0 + w; px++)
			if (px >= 0 && px < W && py >= 0 && py < H && at(px, py) != 0xAAAAAAAAu)
				n++;
	return n;
}


/* The message hook the click test installs: it records who the message was for. */
static int hook_win, hook_owner;
static void test_hook(uint32_t owner, int win, uint32_t msg, uint64_t wparam, uint64_t lparam)
{
	(void)msg; (void)wparam; (void)lparam;
	hook_win = win;
	hook_owner = (int)owner;
}

int main(void)
{
	fb = malloc((size_t)W * H * 4);
	if (!fb) {
		fprintf(stderr, "  out of memory\n");
		return 1;
	}

	/* ---------- colours ---------- */
	CHECK(gui_rgb(0x12, 0x34, 0x56) == 0x123456);
	CHECK(gui_mix(gui_rgb(0, 0, 0), gui_rgb(255, 255, 255), 1, 2) == gui_rgb(127, 127, 127));
	CHECK(gui_mix(gui_rgb(10, 20, 30), gui_rgb(255, 255, 255), 0, 4) == gui_rgb(10, 20, 30));
	CHECK(gui_mix(gui_rgb(1, 2, 3), gui_rgb(9, 9, 9), 4, 0) == gui_rgb(1, 2, 3));

	/* ---------- pixels and clipping ---------- */
	reset();
	gui_pixel(&screen, 5, 5, 0xFF0000);
	CHECK(at(5, 5) == 0xFF0000);
	gui_pixel(&screen, -1, 5, 0x00FF00);
	gui_pixel(&screen, W, 5, 0x00FF00);
	gui_pixel(&screen, 5, H, 0x00FF00);
	CHECK(at(0, 5) != 0x00FF00);                 /* off-screen writes are dropped */

	reset();
	surf_clip_set(&screen, 10, 10, 20, 20);
	gui_fill_rect(&screen, 0, 0, 100, 100, 0x112233);
	CHECK(at(10, 10) == 0x112233);
	CHECK(at(29, 29) == 0x112233);
	CHECK(at(30, 30) == 0xAAAAAAAA);             /* outside the clip */
	CHECK(at(9, 10) == 0xAAAAAAAA);
	CHECK(at(0, 0) == 0xAAAAAAAA);
	surf_clip_reset(&screen);
	gui_fill(&screen, 0x445566);
	CHECK(at(0, 0) == 0x445566 && at(W - 1, H - 1) == 0x445566);

	/* ---------- frames and lines ---------- */
	reset();
	gui_frame(&screen, 10, 10, 11, 11, 0x00FF00);
	CHECK(at(10, 10) == 0x00FF00 && at(20, 10) == 0x00FF00);
	CHECK(at(10, 20) == 0x00FF00 && at(20, 20) == 0x00FF00);
	CHECK(at(15, 10) == 0x00FF00 && at(15, 15) == 0xAAAAAAAA);   /* hollow */
	reset();
	gui_line(&screen, 0, 5, 9, 5, 0xFF00FF);
	CHECK(at(0, 5) == 0xFF00FF && at(9, 5) == 0xFF00FF && at(10, 5) == 0xAAAAAAAA);
	gui_line(&screen, 3, 0, 3, 4, 0xFFFF00);
	CHECK(at(3, 0) == 0xFFFF00 && at(3, 4) == 0xFFFF00);

	/* ---------- text ---------- */
	CHECK(gui_text_width("abc", 3) == 24);
	CHECK(gui_text_fit(80) == 10);
	CHECK(gui_text_fit(7) == 0);
	reset();
	gui_text(&screen, 0, 0, "A", 1, 0xFFFFFF, 0x000000);
	/* the glyph covers its whole 8x16 cell: background and ink both land */
	int lit = 0;
	for (int y = 0; y < GUI_FONT_H; y++)
		for (int x = 0; x < GUI_FONT_W; x++) {
			CHECK(at(x, y) == 0xFFFFFF || at(x, y) == 0x000000);
			if (at(x, y) == 0xFFFFFF)
				lit++;
		}
	CHECK(lit > 10 && lit < 100);
	CHECK(at(8, 0) == 0xAAAAAAAA);                /* the next cell is untouched */

	reset();
	gui_text(&screen, 0, 0, " ", 1, 0xFFFFFF, GUI_TRANSPARENT);
	CHECK(at(0, 0) == 0xAAAAAAAA);                /* transparent background leaves it alone */
	/* a character outside ASCII prints as '?' rather than nothing */
	reset();
	gui_text(&screen, 0, 0, "\x01", 1, 0xFFFFFF, 0x000000);
	CHECK(at(0, 0) == 0x000000 || at(0, 0) == 0xFFFFFF);

	/* ---------- windows: geometry ---------- */
	wm_init(W, H);
	CHECK(wm_screen_width() == W && wm_screen_height() == H);
	CHECK(wm_count() == 0);
	CHECK(wm_focused() == NULL);

	/* ---------- the taskbar's geometry table ---------- */
	int tbx = 0, tby = 0, tbw = 0, tbh = 0;
	wm_taskbar_rect(&tbx, &tby, &tbw, &tbh);
	CHECK(wm_taskbar_dock() == WM_TASKBAR_BOTTOM);
	CHECK(tbx == 0 && tbw == W && tbh == wm_taskbar_height());
	CHECK(tby == H - tbh);                    /* the bar stands on the bottom edge */
	int bar_h = tbh;
	/* the thickness has a floor and a ceiling: one row of the target's bar, and half the screen */
	wm_taskbar_set_thickness(1);
	CHECK(wm_taskbar_thickness() >= 21 && wm_taskbar_thickness() < bar_h);
	wm_taskbar_set_thickness(H * 2);
	CHECK(wm_taskbar_thickness() == H / 2);
	wm_taskbar_set_thickness(bar_h);
	CHECK(wm_taskbar_thickness() == bar_h);
	/* each dock puts the bar on its own edge, with the whole length of that edge */
	wm_taskbar_set_dock(WM_TASKBAR_LEFT);
	wm_taskbar_rect(&tbx, &tby, &tbw, &tbh);
	CHECK(tbx == 0 && tby == 0 && tbw == bar_h && tbh == H);
	wm_taskbar_set_dock(WM_TASKBAR_RIGHT);
	wm_taskbar_rect(&tbx, &tby, &tbw, &tbh);
	CHECK(tbx == W - bar_h && tbw == bar_h && tbh == H);
	wm_taskbar_set_dock(WM_TASKBAR_TOP);
	wm_taskbar_rect(&tbx, &tby, &tbw, &tbh);
	CHECK(tby == 0 && tbw == W && tbh == bar_h);
	/* an edge that does not exist is refused, not taken */
	wm_taskbar_set_dock(9);
	CHECK(wm_taskbar_dock() == WM_TASKBAR_TOP);
	/* the lock is a flag, and it starts locked so the bar cannot be dragged tby accident */
	CHECK(wm_taskbar_locked());
	wm_taskbar_set_locked(false);
	CHECK(!wm_taskbar_locked());
	wm_taskbar_set_locked(true);
	wm_taskbar_set_dock(WM_TASKBAR_BOTTOM);

	/* the bar's own drag, through the same mouse entry point the desktop uses: the inner edge
	 * changes the thickness and the body moves the bar, and a locked bar does neither */
	/* a press on the desktop first: a menu left open by an earlier check would spend the next
	 * click on closing itself, and the bar would never see it */
	wm_mouse_buttons(W / 2, H / 2, true, false);
	wm_mouse_buttons(W / 2, H / 2, false, false);
	int before = wm_taskbar_thickness();
	wm_mouse_buttons(W / 2, H - before + 1, true, false);   /* the bar's inner edge */
	wm_mouse_move(W / 2, H - before - 40);
	wm_mouse_buttons(W / 2, H - before - 40, false, false);
	CHECK(wm_taskbar_thickness() == before);              /* locked: the edge did not follow */
	wm_taskbar_set_locked(false);
	wm_mouse_buttons(W / 2, H - before + 1, true, false);
	wm_mouse_move(W / 2, H - before - 40);
	wm_mouse_buttons(W / 2, H - before - 40, false, false);
	CHECK(wm_taskbar_thickness() == before + 40);         /* unlocked: it did */
	wm_taskbar_set_thickness(before);
	wm_taskbar_set_locked(true);
	wm_mouse_buttons(W / 2, H - before + 20, true, false);  /* the body of the bar */
	wm_mouse_move(4, H / 2);
	wm_mouse_buttons(4, H / 2, false, false);
	CHECK(wm_taskbar_dock() == WM_TASKBAR_BOTTOM);        /* locked: it stays where it was */
	wm_taskbar_set_locked(false);
	wm_mouse_buttons(W / 2, H - before + 20, true, false);
	wm_mouse_move(4, H / 2);
	wm_mouse_buttons(4, H / 2, false, false);
	CHECK(wm_taskbar_dock() == WM_TASKBAR_LEFT);          /* unlocked: dropped at the nearest edge */
	wm_taskbar_set_locked(true);
	wm_taskbar_set_dock(WM_TASKBAR_BOTTOM);
	wm_taskbar_set_thickness(wm_taskbar_height());
	struct wm_window *a = wm_open("one", 20, 30, 100, 80, 0, false);
	CHECK(a != NULL);
	CHECK(a->id == 1 && a->x == 20 && a->y == 30 && a->w == 100 && a->h == 80);
	CHECK(wm_focused() == a);
	/* a window that can scroll reserves the scrollbar's strip, so text never wraps under it */
	CHECK(wm_content_cols(a) == (100 - 2 * WM_PAD - 2 * WM_BORDER - WM_SCROLL_W) / GUI_FONT_W);
	CHECK(wm_visible_rows(a) == (80 - WM_TITLE_H - 2 * WM_PAD - 2 * WM_BORDER) / WM_LINE_H);

	/* a window is never left hanging off the screen */
	int wax = 0, way = 0, waw = 0, wah = 0;
	wm_work_area(&wax, &way, &waw, &wah);
	struct wm_window *off = wm_open("edge", W - 5, H - 5, 100, 80, 0, false);
	CHECK(off->x + off->w <= W);
	CHECK(off->y + off->h <= way + wah);
	CHECK(off->y >= WM_TOP_BAR);
	wm_close(off->id);
	struct wm_window *neg = wm_open("negative", -50, -50, 100, 80, 0, false);
	CHECK(neg->x == 0 && neg->y == WM_TOP_BAR);
	wm_close(neg->id);

	/* a title longer than the window is truncated, not overflowed */
	struct wm_window *t = wm_open("a title that is far too long for the window", 0, 0, 60, 60, 0, false);
	CHECK(strlen(t->title) == WM_TITLE_MAX);
	wm_close(t->id);

	/* ---------- windows: z-order, hit testing, focus ---------- */
	CHECK(wm_count() == 1);
	struct wm_window *b = wm_open("two", 40, 50, 100, 80, 0, false);
	CHECK(wm_count() == 2);
	CHECK(wm_at(0) == a && wm_at(1) == b);
	CHECK(wm_hit(45, 55) == b);                    /* the top window wins */
	CHECK(wm_hit(25, 35) == a);
	CHECK(wm_hit(5, 5) == NULL);                   /* the bar is not a window */
	/* raising moves the struct, so from here on the test finds windows by id */
	int a_id = a->id, b_id = b->id;
	wm_raise(a_id);
	CHECK(wm_at(1)->id == a_id && wm_at(0)->id == b_id);
	CHECK(wm_hit(45, 55)->id == a_id);
	CHECK(wm_focused()->id == a_id);
	wm_focus_next();
	CHECK(wm_focused()->id == b_id);
	CHECK(wm_close(b_id));
	CHECK(wm_count() == 1);
	CHECK(wm_focused()->id == a_id);
	CHECK(!wm_close(999));
	a = wm_find(a_id);
	CHECK(a != NULL);

	/* ---------- windows: text, wrapping, scrolling ---------- */
	wm_clear(a);
	wm_write_line(a, "hello");
	CHECK(strcmp(a->line[0], "hello") == 0);
	CHECK(a->lines == 1);
	CHECK(!a->typing);
	wm_write_line(a, "world");
	CHECK(a->lines == 2 && strcmp(a->line[1], "world") == 0);
	CHECK(strcmp(a->line[0], "hello") == 0);       /* the first line is still there */

	unsigned cols = wm_content_cols(a);
	char long_line[200];
	memset(long_line, 'x', sizeof(long_line) - 1);
	long_line[sizeof(long_line) - 1] = '\0';
	wm_clear(a);
	wm_write(a, long_line, cols + 5);
	CHECK(strlen(a->line[0]) == cols);              /* wrapped at the content width */
	CHECK(a->lines >= 2);
	CHECK(a->col == 5);

	wm_clear(a);
	for (int i = 0; i < (int)WM_MAX_LINES + 10; i++) {
		char buf[32];
		snprintf(buf, sizeof(buf), "line %d", i);
		wm_write_line(a, buf);
	}
	CHECK(a->lines <= WM_MAX_LINES);
	CHECK(a->first > 0);                            /* it scrolled to the end */
	CHECK(strncmp(a->line[a->lines - 1], "line ", 5) == 0);

	/* typing and backspace */
	wm_clear(a);
	wm_begin_line(a);
	wm_putc(a, 'a');
	wm_putc(a, 'b');
	CHECK(strcmp(a->line[a->lines - 1], "ab") == 0);
	wm_backspace(a);
	CHECK(strcmp(a->line[a->lines - 1], "a") == 0);
	wm_backspace(a);
	wm_backspace(a);
	CHECK(strcmp(a->line[a->lines - 1], "") == 0);

	/* ---------- owners ---------- */
	struct wm_window *o1 = wm_open("cup 7", 0, 0, 80, 60, 7, false);
	struct wm_window *o2 = wm_open("cup 7 again", 0, 0, 80, 60, 7, false);
	CHECK(o1 && o2 && wm_owner_window(7) == o1);
	wm_close_owner(7);
	CHECK(wm_owner_window(7) == NULL);
	wm_close_owner(0);                              /* the kernel's own windows are not closed */

	/* ---------- rendering: the desktop and the taskbar ---------- */
	wm_init(W, H);
	theme_init();
	wm_set_banner("Emberix");
	wm_set_status("ready");
	wm_set_clock("12:00");
	wm_set_start("Hearth", NULL);
	CHECK(strcmp(wm_status_text(), "ready") == 0);
	const struct gui_theme *th = theme_current();
	reset();
	wm_render(&screen);
	CHECK(at(W / 2, H / 2) == th->desktop);                 /* the desktop */
	/* The taskbar is glass: the blurred wallpaper under it, tinted with the theme's bar
	 * gradient and lit along its top edge. A glass pixel is a blur of whatever is behind it, so
	 * the checks below are the properties that matter rather than a formula that would have to
	 * be rewritten whenever the blur changes. */
	uint32_t bar_mid = at(W / 2, H - wm_taskbar_height() + 15);
	CHECK(bar_mid != th->desktop);                    /* the bar is not the bare desktop */
	CHECK(luma(at(W / 2, H - wm_taskbar_height() + 1)) > luma(bar_mid) + 10);   /* the lit line, row 1 */
	CHECK(wm_sidebar_width() == 0);                          /* too narrow a screen for one */
	/* The start button is the target's: a dark navy pill flush with the screen's left edge,
	 * rounded on its right, carrying the Hearth spark and the italic label. The field is sampled
	 * just inside the rim and below the gloss, where nothing else is drawn on it. */
	uint32_t sb_field = at(2, H - wm_taskbar_height() + wm_taskbar_height() / 2);
	CHECK(blue_of(sb_field) > red_of(sb_field) + 30);      /* navy, not the old green */
	CHECK(luma(sb_field) < 120);
	/* and the spark is on it: white, so its pixels are much brighter than the pill they sit on */
	int spark_white = 0;
	for (int py = H - wm_taskbar_height() + 4; py < H - 4; py++)
		for (int px = 6; px < 6 + 16; px++)
			if (luma(at(px, py)) > 200)
				spark_white++;
	CHECK(spark_white > 20);
	/* the clock is drawn at the right end, in white over the bar */
	int clock_ink = 0;
	for (int px = W - 70; px < W - 2; px++)
		for (int py = H - wm_taskbar_height() + 5; py < H - 4; py++)
			if (luma(at(px, py)) > luma(bar_mid) + 60)
				clock_ink++;
	CHECK(clock_ink > 10);
	/* The notification area: what it holds is what it is wide, and removing an icon closes the
	 * gap instead of leaving a hole where it was. A handle that is not in the tray is refused, so
	 * a program that removes twice cannot take out somebody else's icon. */
	int base_w = wm_tray_width();
	int t1 = wm_tray_add(NULL, "one");
	int t2 = wm_tray_add(NULL, "two");
	int t3 = wm_tray_add(NULL, "three");
	CHECK(t1 > 0 && t2 > t1 && t3 > t2);
	CHECK(wm_tray_count() == 3);
	int three_w = wm_tray_width();
	CHECK(three_w > base_w);
	CHECK(wm_tray_remove(t2));                  /* the middle one */
	CHECK(wm_tray_count() == 2);
	int two_w = wm_tray_width();
	CHECK(two_w < three_w);                     /* the gap closed: narrower, not the same */
	CHECK(wm_tray_remove(t1) && wm_tray_remove(t3));
	CHECK(wm_tray_count() == 0);
	CHECK(wm_tray_width() == base_w);           /* back to what it was, not a high-water mark */
	CHECK(!wm_tray_remove(t2));                 /* a handle already gone */
	CHECK(!wm_tray_remove(0));
	/* and the tray it reserves room for in the task buttons follows it */
	wm_render(&screen);
	int quiet = wm_tray_width();
	int t4 = wm_tray_add(NULL, "again");
	CHECK(wm_tray_width() > quiet);
	CHECK(wm_tray_remove(t4));
	/* The version label sits over the desktop's bottom right corner: the mark and the public
	 * version in the bitmap face, both hard pixels. Counted over the band rather than one row,
	 * because a bitmap glyph has blank rows inside its own box. */
	int label_ink = 0, label_dark = 0;
	for (int py = H - wm_taskbar_height() - 50; py < H - wm_taskbar_height() - 2; py++)
		for (int px = 0; px < W - 2; px++) {
			uint32_t c = at(px, py);
			if (c == 0xFFFFFFu)
				label_ink++;
			if (c == 0x0B1B2Bu)
				label_dark++;
		}
	CHECK(label_ink > 50);       /* the letters are there */
	CHECK(label_dark > 20);      /* and the mark beside them: a dark cloth with the word
				      * knocked out of its light band */

	/* ---------- rendering: a window ---------- */
	struct wm_window *w = wm_open("Window", 30, 40, 120, 90, 0, false);
	wm_write_line(w, "inside");
	reset();
	wm_render(&screen);
	/* rounded corners: the window's outer corner pixels show no frame */
	CHECK(at(30, 40) == th->desktop);
	CHECK(at(30 + 120 - 1, 40) != th->frame_focus &&
	      at(30 + 120 - 1, 40) != th->title_focus_top);
	/* the focused border ring runs down the sides */
	CHECK(at(30, 40 + 50) == th->frame_focus);
	CHECK(at(30 + 120 - 1, 40 + 50) == th->frame_focus);
	/* the title bar is the focused gradient, light end at the top, inside the frame. When the
	 * theme carries a measured ramp the ends are the ramp's own ends: the bar is painted
	 * scanline by scanline and the two-colour pair is only the fallback. */
	uint32_t want_top = th->title_ramp && th->title_ramp_n >= 2 ? th->title_ramp[0]
								   : th->title_focus_top;
	uint32_t want_bot = th->title_ramp && th->title_ramp_n >= 2
				    ? th->title_ramp[th->title_ramp_n - 1]
				    : th->title_focus_bottom;
	CHECK(at(90, 40) == want_top);            /* the bar is the window's top edge */
	CHECK(at(90, 40 + WM_BORDER + WM_TITLE_H - 1) == want_bot);
	/* the body keeps the window colour */
	CHECK(at(90, 40 + WM_BORDER + WM_TITLE_H + 30) == th->window_bg);
	/* a soft shadow sits to the right and below: darker than the desktop */
	uint32_t sh = at(30 + 120 + 2, 40 + 45);
	CHECK(sh != th->desktop);
	CHECK((sh & 0xFF) < (th->desktop & 0xFF));
	CHECK(((sh >> 8) & 0xFF) <= ((th->desktop >> 8) & 0xFF));
	/* nothing was painted past the shadow's reach */
	CHECK(at(29, 40) == th->desktop);
	CHECK(at(30 + 120 + 6, 40 + 45) == th->desktop);
	CHECK(at(60, 40 + 90 + 6) == th->desktop);
	/* the text landed in the content area */
	int cx, cy, cw, ch;
	wm_content_rect(w, &cx, &cy, &cw, &ch);
	int ink = 0;
	for (int py = cy; py < cy + WM_LINE_H; py++)
		for (int px = cx; px < cx + 60; px++)
			if (at(px, py) != th->window_bg)
				ink++;
	CHECK(ink > 20);

	/* an unfocused window draws with the plain frame and the quiet title gradient */
	struct wm_window *u = wm_open("Other", 100, 100, 100, 70, 0, false);
	CHECK(wm_focused() == u);
	reset();
	wm_render(&screen);
	CHECK(at(100, 100 + 40) == th->frame_focus);            /* the focused one is now this */
	CHECK(at(30, 40 + 50) == th->frame);                    /* the other is not */
	uint32_t want_top_off = th->title_ramp_off && th->title_ramp_off_n >= 2
					? th->title_ramp_off[0]
					: th->title_top;
	uint32_t want_bot_off = th->title_ramp_off && th->title_ramp_off_n >= 2
					? th->title_ramp_off[th->title_ramp_off_n - 1]
					: th->title_bottom;
	CHECK(at(90, 40) == want_top_off);
	CHECK(at(90, 40 + WM_BORDER + WM_TITLE_H - 1) == want_bot_off);
	wm_close(u->id);

	/* a dialog takes the dialog border and draws a right-aligned OK button */
	struct wm_window *d = wm_open("Error", 50, 60, 140, 80, 0, true);
	CHECK(d->dialog);
	reset();
	wm_render(&screen);
	CHECK(at(50, 60 + 40) == th->dialog_frame);             /* the left edge, below the bar */
	int bw = fnt_width(&font_ui, "OK", 2) + 24;
	int bx = 50 + 140 - WM_BORDER - WM_PAD - bw;
	int by = 60 + 80 - WM_BORDER - WM_PAD - (WM_BTN_ROW - 8);
	CHECK(at(bx + bw / 2, by + 2) ==
	      gui_mix(th->button_hi, th->button_lo, 1, WM_BTN_ROW - 8 - 3));
	CHECK(at(60, 60 + 80 - WM_BORDER - WM_PAD - 4) == th->window_bg); /* left of the button */
	wm_close(d->id);

	/* a row icon draws at the left of its line and the text shifts right */
	static uint32_t icon_px[16 * 16];
	for (int i = 0; i < 16 * 16; i++)
		icon_px[i] = 0xFFFF0000u;
	struct image icon = { 16, 16, icon_px, 16 * 16 };
	wm_clear(w);
	wm_write_line(w, "file.txt");
	wm_set_line_icon(w, &icon);
	reset();
	wm_render(&screen);
	wm_content_rect(w, &cx, &cy, &cw, &ch);
	CHECK(at(cx + 8, cy + 8) == 0xFFFF0000u);
	int moved = 0;
	for (int py = cy; py < cy + WM_LINE_H; py++)
		for (int px = cx + WM_ICON + WM_PAD; px < cx + 70; px++)
			if (at(px, py) != th->window_bg)
				moved++;
	CHECK(moved > 10);                                  /* the text moved right */
	/* the caret follows the proportional width of what is typed */
	wm_clear(w);
	wm_begin_line(w);
	wm_putc(w, 'i');
	wm_putc(w, 'w');
	reset();
	wm_render(&screen);
	int caret_x = cx + fnt_width(&font_mono, "iw", 2);
	CHECK(at(caret_x, cy + WM_LINE_H - 3) == th->accent);

	/* ---------- the glass primitives: a translucent fill and a box blur ---------- */
	{
		static uint32_t px[64 * 64];
		static uint32_t buf[64];
		struct surface s2;
		surf_init(&s2, px, 64, 64, 64);
		gui_fill(&s2, 0x000000u);
		gui_blend_rect(&s2, 0, 0, 8, 8, 0xFFFFFFu, 0);
		CHECK(px[0] == 0x000000u);
		gui_blend_rect(&s2, 0, 0, 8, 8, 0xFFFFFFu, 255);
		CHECK(px[0] == 0xFFFFFFu);
		gui_fill(&s2, 0x000000u);
		gui_blend_rect(&s2, 0, 0, 8, 8, 0xFFFFFFu, 128);
		CHECK(((px[0] >> 16) & 0xFF) >= 120 && ((px[0] >> 16) & 0xFF) <= 136);
		gui_fill(&s2, 0x000000u);
		surf_clip_set(&s2, 0, 0, 4, 4);
		gui_blend_rect(&s2, 0, 0, 16, 16, 0xFFFFFFu, 255);
		CHECK(px[0] == 0xFFFFFFu);
		CHECK(px[5] == 0x000000u);
		surf_clip_reset(&s2);

		/* an edge inside the blurred rectangle is what a blur acts on: the rectangle's own
		 * border is replicated, so it stays as it was */
		gui_fill(&s2, 0x000000u);
		gui_fill_rect(&s2, 26, 26, 12, 12, 0xFFFFFFu);
		gui_box_blur(&s2, 16, 16, 32, 32, 4, buf);
		uint32_t just_out = px[28 * 64 + 24];      /* beside the white square */
		CHECK(just_out != 0x000000u);              /* black picked up some white */
		CHECK(((just_out >> 16) & 0xFF) < 0xC0);   /* but it is not white either */
		CHECK(px[32 * 64 + 32] == 0xFFFFFFu);      /* the middle of the square holds */
		CHECK(px[15 * 64 + 15] == 0x000000u);      /* outside the rectangle: untouched */
		CHECK(px[50 * 64 + 50] == 0x000000u);
		/* radius 0 and a negative radius do nothing */
		gui_fill(&s2, 0x000000u);
		gui_fill_rect(&s2, 26, 26, 12, 12, 0xFFFFFFu);
		gui_box_blur(&s2, 16, 16, 32, 32, 0, buf);
		CHECK(px[28 * 64 + 24] == 0x000000u);
		gui_box_blur(&s2, 16, 16, 32, 32, -3, buf);
		CHECK(px[28 * 64 + 24] == 0x000000u);
		/* a huge radius is clamped and still works */
		gui_box_blur(&s2, 16, 16, 32, 32, 9999, buf);
		CHECK(px[28 * 64 + 24] != 0x000000u);
		gui_box_blur(&s2, 16, 16, 32, 32, 4, NULL);
		gui_box_blur(&s2, -100, -100, 4, 4, 4, buf);
		gui_box_blur(NULL, 0, 0, 4, 4, 4, buf);
	}

	/* ---------- the glass frame ---------- */
	{
		static uint32_t wp[64 * 48];
		for (int y = 0; y < 48; y++)
			for (int x = 0; x < 64; x++)
				wp[y * 64 + x] = 0xFF000000u | ((uint32_t)(x * 4) << 16) |
						 ((uint32_t)(y * 5) << 8) | 0x20u;
		struct image wall = { 64, 48, wp, 64 * 48 };
		uint32_t *gp = malloc(640 * 480 * 4);
		struct surface g;
		CHECK(gp != NULL);
		surf_init(&g, gp, 640, 480, 640);
		wm_init(640, 480);
		wm_set_wallpaper(&wall);
		CHECK(wm_glass() == false);            /* off until it is asked for */
		wm_render(&g);
		uint32_t bare_corner = gp[30 * 640 + 40];   /* the wallpaper, no window on it */
		uint32_t bare_ring = gp[60 * 640 + 42];
		struct wm_window *gw = wm_open("Glass", 40, 30, 320, 200, 0, false);
		CHECK(gw != NULL);
		wm_render(&g);
		uint32_t classic_corner = gp[30 * 640 + 40];
		uint32_t classic_ring = gp[60 * 640 + 42];
		uint32_t classic_bar = gp[40 * 640 + 200];
		uint32_t classic_inside = gp[34 * 640 + 44];
		wm_set_glass(true);
		CHECK(wm_glass() == true);
		wm_render(&g);
		uint32_t glass_corner = gp[30 * 640 + 40];
		uint32_t glass_ring = gp[60 * 640 + 42];
		uint32_t glass_bar = gp[40 * 640 + 200];
		uint32_t glass_inside = gp[34 * 640 + 44];
		/* the desktop's own wallpaper sampling, for comparison with the cached copy */
		CHECK(bare_corner == wp[3 * 64 + 4]);
		/* the classic frame's rounded corner is transparent, so the wallpaper shows there too */
		CHECK(classic_corner == bare_corner);
		CHECK(glass_ring != classic_ring);     /* the frame is the wallpaper now */
		CHECK(glass_bar != classic_bar);       /* so is the title bar */
		/* The rounded corner is a cut in the glass: the pixel saved from the screen before the
		 * window was drawn shows through unchanged, which is the desktop that was there. */
		CHECK(glass_corner == bare_corner);
		/* a pixel inside the round is glass, not the picture */
		CHECK(glass_inside != wp[4 * 64 + 4]);
		CHECK(glass_inside != classic_inside);
		/* and the ring is neither the wallpaper nor the opaque frame: it is blurred and tinted */
		CHECK(glass_ring != bare_ring);
		/* switching it off draws exactly what it drew before */
		wm_set_glass(false);
		wm_render(&g);
		CHECK(gp[60 * 640 + 42] == classic_ring);
		CHECK(gp[40 * 640 + 200] == classic_bar);
		CHECK(gp[34 * 640 + 44] == classic_inside);
		/* with no wallpaper there is nothing to blur: the classic frame comes back */
		wm_set_wallpaper(NULL);
		wm_set_glass(true);
		wm_render(&g);
		CHECK(gp[60 * 640 + 42] == classic_ring);
		CHECK(gp[40 * 640 + 200] == classic_bar);
		free(gp);
	}

	/* ---------- the animations ---------- */
	{
		wm_init(640, 480);
		wm_set_glass(false);
		wm_set_animations(false);
		struct wm_window *still = wm_open("Still", 100, 100, 200, 120, 0, false);
		CHECK(still != NULL);
		CHECK(!wm_animating());                /* off: nothing moves */
		int ax = 0, ay = 0, aw = 0, ah = 0;
		wm_draw_rect(still, &ax, &ay, &aw, &ah);
		CHECK(ax == still->x && aw == still->w);

		wm_set_animations(true);
		CHECK(wm_animations() == true);
		wm_tick(1000);
		struct wm_window *moves = wm_open("Moves", 200, 120, 240, 160, 0, false);
		CHECK(moves != NULL);
		CHECK(wm_animating());
		wm_draw_rect(moves, &ax, &ay, &aw, &ah);
		CHECK(aw < moves->w && ah < moves->h); /* it opens from a smaller frame */
		CHECK(ax > moves->x && ay > moves->y); /* about its own centre */
		CHECK(ax + aw < moves->x + moves->w);
		wm_tick(1075);                         /* half way */
		int bx = 0, by = 0, bw = 0, bh = 0;
		wm_draw_rect(moves, &bx, &by, &bw, &bh);
		CHECK(bw > aw && bw < moves->w);       /* growing towards the final size */
		CHECK(bh > ah && bh < moves->h);
		wm_tick(1000 + 150);                   /* the animation's own length */
		CHECK(!wm_animating());
		wm_draw_rect(moves, &ax, &ay, &aw, &ah);
		CHECK(ax == moves->x && ay == moves->y && aw == moves->w && ah == moves->h);

		/* closing: the window stays while it shrinks, and leaves when it is done */
		int id = moves->id;
		int final_w = moves->w;
		CHECK(wm_close_animated(id));
		CHECK(wm_find(id) != NULL);
		CHECK(wm_animating());
		wm_tick(1000 + 150 + 40);
		struct wm_window *shrinking = wm_find(id);
		CHECK(shrinking != NULL);
		wm_draw_rect(shrinking, &ax, &ay, &aw, &ah);
		CHECK(aw < final_w);
		wm_tick(1000 + 150 + 150);
		CHECK(wm_find(id) == NULL);
		CHECK(!wm_animating());

		/* switching animations off mid-flight leaves every window at its own rectangle */
		wm_tick(2000);
		struct wm_window *mid = wm_open("Mid", 60, 60, 200, 120, 0, false);
		CHECK(mid != NULL);
		CHECK(wm_animating());
		wm_set_animations(false);
		CHECK(!wm_animating());
		wm_draw_rect(mid, &ax, &ay, &aw, &ah);
		CHECK(ax == mid->x && aw == mid->w);

		/* a window that is already closing leaves at once when the animations are switched off:
		 * nothing would ever move it again */
		wm_set_animations(true);
		wm_tick(3500);
		struct wm_window *stuck = wm_open("Stuck", 70, 70, 200, 120, 0, false);
		CHECK(stuck != NULL);
		int stuck_id = stuck->id;
		wm_tick(4000);
		CHECK(wm_close_animated(stuck_id));
		CHECK(wm_find(stuck_id) != NULL);
		wm_set_animations(false);
		CHECK(wm_find(stuck_id) == NULL);
		CHECK(!wm_animating());
		wm_set_animations(false);

		/* a window with animations off closes at once, and one that is already closing closes
		 * at once too */
		int still_id = still->id;
		CHECK(wm_close(still_id));
		CHECK(wm_find(still_id) == NULL);
		wm_set_animations(true);
		wm_tick(3000);
		struct wm_window *twice = wm_open("Twice", 80, 80, 200, 120, 0, false);
		CHECK(twice != NULL);
		int tid = twice->id;
		CHECK(wm_close_animated(tid));
		CHECK(wm_close_animated(tid));         /* asking twice must not leave a ghost */
		wm_tick(3000 + 400);
		CHECK(wm_find(tid) == NULL);
		wm_set_animations(false);
	}

	/* ---------- the controls ---------- */
	{
		reset();
		ui_button(&screen, 10, 10, 90, 24, "OK", UI_BTN_NORMAL);
		uint32_t face = at(55, 22);
		CHECK(face != 0xAAAAAAAAu);
		CHECK(ink_in(101, 8, 80, 30) == 0);        /* nothing outside the button */
		reset();
		ui_button(&screen, 10, 10, 90, 24, "OK", UI_BTN_PRESSED);
		CHECK(at(55, 22) != face);                  /* the pressed face is a different colour */
		/* a label too long for its box is cut at a character boundary, never drawn past it */
		reset();
		ui_button(&screen, 10, 10, 50, 24, "a label far too long for this button", UI_BTN_NORMAL);
		CHECK(ink_in(62, 8, 60, 30) == 0);
		/* the text field: white inside, a dark 1 px border, a caret only when focused */
		reset();
		ui_textfield(&screen, 10, 10, 120, 22, "hello", 5, 5, true);
		CHECK(at(70, 20) == 0xFFFFFFu);
		CHECK(at(10, 20) == 0x7C848Eu);
		/* the caret is ink of its own: the focused field has more non-white pixels in it */
		int field_focused = count_colour(11, 11, 118, 20, 0xFFFFFFu);
		reset();
		ui_textfield(&screen, 10, 10, 120, 22, "hello", 5, -1, false);
		CHECK(count_colour(11, 11, 118, 20, 0xFFFFFFu) > field_focused);
		/* a value longer than the box shows its tail, inside the box */
		reset();
		ui_textfield(&screen, 10, 10, 60, 22, "a very long value indeed", 24, 24, true);
		CHECK(ink_in(71, 8, 40, 26) == 0);
		/* the check box and the radio put their mark inside their own box */
		reset();
		ui_checkbox(&screen, 10, 10, "on", false, false);
		CHECK(count_colour(10, 10, 15, 22, 0x1E5F9Eu) == 0);   /* no tick when clear */
		reset();
		ui_checkbox(&screen, 10, 10, "on", true, false);
		CHECK(count_colour(10, 10, 15, 22, 0x1E5F9Eu) > 8);    /* a tick when checked */
		reset();
		ui_radio(&screen, 10, 10, "x", false, false);
		CHECK(count_colour(10, 10, 15, 22, 0x1E5F9Eu) == 0);   /* no dot when unchosen */
		reset();
		ui_radio(&screen, 10, 10, "x", true, false);
		CHECK(count_colour(10, 10, 15, 22, 0x1E5F9Eu) > 8);    /* a dot when chosen */
		/* a menu panel grows with its rows and draws its own border */
		reset();
		const char *const items[] = {"New", "-", "Close"};
		int mh = ui_menu(&screen, 10, 10, 100, items, 3, 0);
		CHECK(mh > 2 * UI_ROW_H);
		CHECK(at(10, 10) != 0xAAAAAAAAu);
	}

	/* ---------- the Aero frame, the caption buttons and maximise ---------- */
	{
		static uint32_t wall[64 * 48];
		for (int i = 0; i < 64 * 48; i++)
			wall[i] = gui_rgb((uint8_t)(i & 0xFF), 0x30, 0x60);
		struct image wimg;
		memset(&wimg, 0, sizeof(wimg));
		wimg.w = 64;
		wimg.h = 48;
		wimg.px = wall;
		wimg.cap_px = 64 * 48;
		wm_init(W, H);
		wm_set_wallpaper(&wimg);
		wm_set_glass(true);
		wm_set_banner("Emberix");
		wm_set_clock("12:00");
		wm_set_start("Hearth", NULL);
		struct wm_window *g = wm_open("Glass", 20, 20, 180, 120, 0, false);
		CHECK(g != NULL);
		int gid = g->id;
		reset();
		wm_render(&screen);
		/* The frame is glass over the wallpaper and the bar carries the shape measured off the
		 * Windows 7 reference: a dark top edge, a light band two thirds down, a shade darker
		 * again where it meets the client. Sampled left of the centred title. */
		int sx = 20 + WM_BORDER + 10;
		uint32_t f_top = at(sx, 20 + WM_BORDER + 1);
		uint32_t f_mid = at(sx, 20 + WM_BORDER + WM_TITLE_H * 3 / 5);
		uint32_t f_bot = at(sx, 20 + WM_BORDER + WM_TITLE_H - 2);
		CHECK(f_top != th->window_bg);
		CHECK(luma(f_mid) > luma(f_top));
		CHECK(luma(f_mid) > luma(f_bot));
		CHECK(at(110, 20 + WM_BORDER + WM_TITLE_H + 50) == th->window_bg);
		/* three separate caption buttons in the bar, in Windows' order, and the close one is
		 * the rightmost */
		int bx0, by0, bw0, bh0, bx1, by1, bw1, bh1, bx2, by2, bw2, bh2;
		CHECK(wm_caption_rect(gid, 0, &bx0, &by0, &bw0, &bh0));
		CHECK(wm_caption_rect(gid, 1, &bx1, &by1, &bw1, &bh1));
		CHECK(wm_caption_rect(gid, 2, &bx2, &by2, &bw2, &bh2));
		CHECK(bx0 < bx1 && bx1 < bx2);
		CHECK(bx2 + bw2 <= 20 + 180);
		CHECK(by0 >= 20 && by0 + bh0 <= 20 + WM_BORDER + WM_TITLE_H);
		/* three buttons side by side in one capsule: adjacent, never overlapping, and each
		 * one wide enough to hold its glyph */
		CHECK(bx1 >= bx0 + bw0 && bx2 >= bx1 + bw1);
		CHECK(bw0 >= 20 && bw1 >= 20 && bw2 >= 20);
		/* the pointer over the close button turns it red */
		wm_mouse_move(bx2 + bw2 / 2, by2 + bh2 / 3);
		reset();
		wm_render(&screen);
		uint32_t close_face = at(bx2 + bw2 / 2, by2 + bh2 / 4);
		CHECK(red_of(close_face) > blue_of(close_face) + 60);
		/* and a click there closes the window */
		wm_mouse_buttons(bx2 + bw2 / 2, by2 + bh2 / 2, true, false);
		wm_mouse_buttons(bx2 + bw2 / 2, by2 + bh2 / 2, false, false);
		CHECK(wm_find(gid) == NULL);
		/* the maximise button fills the desktop, and the same click puts it back */
		struct wm_window *m = wm_open("Max", 40, 30, 120, 100, 0, false);
		CHECK(m != NULL);
		int mid = m->id;
		int mx, my, mw, mh;
		CHECK(wm_caption_rect(mid, 1, &mx, &my, &mw, &mh));
		wm_mouse_buttons(mx + mw / 2, my + mh / 2, true, false);
		wm_mouse_buttons(mx + mw / 2, my + mh / 2, false, false);
		struct wm_window *mm = wm_find(mid);
		CHECK(mm != NULL && wm_maximized(mm));
		CHECK(mm && mm->x == 0 && mm->y == 0 && mm->w == W && mm->h == H - wm_taskbar_height());
		CHECK(wm_caption_rect(mid, 1, &mx, &my, &mw, &mh));
		wm_mouse_buttons(mx + mw / 2, my + mh / 2, true, false);
		wm_mouse_buttons(mx + mw / 2, my + mh / 2, false, false);
		mm = wm_find(mid);
		CHECK(mm && !wm_maximized(mm));
		CHECK(mm && mm->x == 40 && mm->y == 30 && mm->w == 120 && mm->h == 100);
		/* an unfocused window's glass is not the focused one's */
		struct wm_window *f2 = wm_open("Other", 30, 60, 120, 80, 0, false);
		CHECK(f2 != NULL);
		reset();
		wm_render(&screen);
		/* the same point of the bar on each: the unfocused window's glass is the greyed
		 * one, so the two frames cannot be the same colour */
		CHECK(at(40 + WM_BORDER + 10, 30 + WM_BORDER + 6) !=
		      at(30 + WM_BORDER + 10, 60 + WM_BORDER + 6));
		wm_close(mid);
		wm_close(f2->id);
		wm_set_glass(false);
		wm_set_wallpaper(NULL);
	}

	/* ---------- the sidebar: inside its panel, and no line on top of another ---------- */
	{
		enum { BW = 800, BH = 480 };
		uint32_t *big = malloc((size_t)BW * BH * 4);
		CHECK(big != NULL);
		if (big) {
			struct surface bs;
			surf_init(&bs, big, BW, BH, BW);
			wm_init(BW, BH);
			wm_set_glass(false);
			wm_set_banner("Emberix 0.5.25-m5");
			wm_set_clock("12:00");
			wm_set_status("a status line long enough that it has to wrap several times inside "
				      "its card, which is exactly the case that used to run out of the "
				      "panel and over the wallpaper behind it");
			wm_set_mods("shift ctrl");
			wm_set_perf("61 fps");
			wm_set_key_debug("sc 1e");
			wm_render(&bs);
			int sw = wm_sidebar_width();
			CHECK(sw > 0);
			int px0 = BW - sw - 8;
			/* none of the panel's own white text is drawn left of the panel. The band at the
			 * bottom of the desktop is left out: that is the version label, which is drawn in
			 * the desktop's own corner and is not panel text. */
			int outside = 0;
			for (int py = 0; py < BH - wm_taskbar_height() - 60; py++)
				for (int px = 0; px < px0 - 1; px++)
					if (bs.px[(size_t)py * BW + px] == 0xFFFFFFu)
						outside++;
			CHECK(outside == 0);
			/* and none below it */
			int below = 0;
			for (int py = 8 + (BH - wm_taskbar_height() - 16); py < BH - wm_taskbar_height(); py++)
				for (int px = px0; px < BW; px++)
					if (bs.px[(size_t)py * BW + px] == 0xFFFFFFu)
						below++;
			CHECK(below == 0);
			/* the panel did draw its text: white ink inside the status card */
			int inside = 0;
			for (int py = 70; py < 185; py++)
				for (int px = px0; px < BW; px++)
					if (bs.px[(size_t)py * BW + px] == 0xFFFFFFu)
						inside++;
			CHECK(inside > 20);
			free(big);
		}
	}

	/* The Emberix mark: a checkered flag with an ember on it, drawn from the size it is given.
	 * The geometry is pinned here, not just "something was drawn", because the whole point of the
	 * mark is that it stays legible small and never spills outside the box it was handed. */
	{
		enum { MW = 48, MH = 48 };
		uint32_t *mb = malloc(sizeof(uint32_t) * MW * MH);
		struct surface ms;
		for (int i = 0; i < MW * MH; i++)
			mb[i] = 0x123456u;
		surf_init(&ms, mb, MW, MH, MW);
		mark_draw(&ms, 10, 10, 18, &mark_ink_dark);
		int spill = 0;
		for (int y = 0; y < MH; y++)
			for (int x = 0; x < MW; x++)
				if ((x < 10 || x >= 28 || y < 10 || y >= 28) && mb[y * MW + x] != 0x123456u)
					spill++;
		CHECK(spill == 0);
		/* 18 px: a 2 px pole, then three 5 px columns of two rows, so the cloth starts dark at
		 * the top left and alternates, and the ember sits over the middle of the cloth */
		CHECK(mb[11 * MW + 11] == 0xFFFFFFu);   /* the pole */
		CHECK(mb[15 * MW + 14] == 0x0B1B2Bu);   /* cloth, top left */
		CHECK(mb[20 * MW + 24] == 0xDCE6F1u);   /* the band, below the word */
		CHECK(mb[24 * MW + 26] == 0x0B1B2Bu);   /* a checker row still shows below the band */
		int white = 0, black = 0, band = 0, letter = 0;
		for (int y = 10; y < 28; y++)
			for (int x = 10; x < 28; x++) {
				uint32_t c = mb[y * MW + x];
				if (c == 0xFFFFFFu)
					white++;
				if (c == 0x0B1B2Bu)
					black++;
				if (c == 0xDCE6F1u)
					band++;
			}
		/* letter ink is the dark ink inside the band, so the checker cannot inflate it */
		for (int y = 15; y < 22; y++)
			for (int x = 12; x < 28; x++)
				if (mb[y * MW + x] == 0x0B1B2Bu)
					letter++;
		/* the band runs the cloth's full width, and the word is knocked out of it */
		CHECK(white >= 20);
		CHECK(black >= 20);
		CHECK(band >= 20);
		CHECK(letter >= 6);
		CHECK(mb[16 * MW + 11] == 0xFFFFFFu);   /* the pole is still the pole */
		/* the second colourway flips: the same geometry, the inks swapped */
		for (int i = 0; i < MW * MH; i++)
			mb[i] = 0x123456u;
		mark_draw(&ms, 10, 10, 18, &mark_ink_bright);
		CHECK(mb[13 * MW + 14] == 0x2E5C8Au);   /* the checker strip above the band */
		int dark_ember = 0, bright_core = 0;
		for (int y = 10; y < 28; y++)
			for (int x = 10; x < 28; x++) {
				if (mb[y * MW + x] == 0x2E5C8Au)
					dark_ember++;
				if (mb[y * MW + x] == 0x14202Eu)
					bright_core++;
			}
		CHECK(dark_ember >= 10);
		CHECK(bright_core >= 6);   /* and the other colourway's word is its darker one */

		/* the version label: the bitmap face, so the width is exact and every edge is a block */
		for (int i = 0; i < MW * MH; i++)
			mb[i] = 0x123456u;
		int lw = mark_label(&ms, 2, 2, 2, "0.5.29 ALPHA", 0xFFFFFFu, 0x101820u);
		CHECK(lw == 12 * 8 * 2);
		CHECK(mark_label_width(2, "0.5.29 ALPHA") == lw);
		int ink = 0, shade = 0;
		for (int y = 2; y < 2 + 32; y++)
			for (int x = 2; x < 2 + lw; x++) {
				if (mb[y * MW + x] == 0xFFFFFFu)
					ink++;
				if (mb[y * MW + x] == 0x101820u)
					shade++;
			}
		CHECK(ink > 200);                       /* the glyphs are there */
		CHECK(shade > 100);                     /* and the shadow behind them */
		/* nothing drawn below the label's own box */
		spill = 0;
		for (int y = 2 + 38; y < MH; y++)
			for (int x = 0; x < MW; x++)
				if (mb[y * MW + x] != 0x123456u)
					spill++;
		CHECK(spill == 0);

		/* The wordmark: the longest form that fits, in the fixed order EMBER, EMBR, EMR, and
		 * never a smaller scale to squeeze a longer word in. */
		CHECK(strcmp(mark_word_pick(2, 200), "EMBER") == 0);
		CHECK(strcmp(mark_word_pick(2, 80), "EMBER") == 0);   /* exactly five letters wide */
		CHECK(strcmp(mark_word_pick(2, 79), "EMBR") == 0);
		CHECK(strcmp(mark_word_pick(2, 64), "EMBR") == 0);
		CHECK(strcmp(mark_word_pick(2, 63), "EMR") == 0);
		CHECK(strcmp(mark_word_pick(2, 8), "EMR") == 0);      /* no smaller scale, ever */
		CHECK(strcmp(mark_word_pick(1, 40), "EMBER") == 0);
		for (int i = 0; i < MW * MH; i++)
			mb[i] = 0x123456u;
		CHECK(strcmp(mark_word(&ms, 2, 2, 2, 200, 0xFFFFFFu, 0), "EMBER") == 0);
		int word_ink = 0;
		for (int y = 2; y < 2 + 32; y++)
			for (int x = 2; x < 2 + 5 * 16; x++)
				if (mb[y * MW + x] == 0xFFFFFFu)
					word_ink++;
		CHECK(word_ink > 40);                                  /* the letters are drawn */
		CHECK(strcmp(mark_word(&ms, 2, 2, 2, 60, 0xFFFFFFu, 0), "EMR") == 0);

		/* the public version: the milestone suffix is internal and never reaches a person.
		 * The expectation is built from the header rather than written out as a literal, so a
		 * version cut moves the number and the check together instead of leaving a red test
		 * behind - which is what a literal here did when 0.6.0-m1 was cut. */
		char want_public[24], want_label[32];
		unsigned n = 0;
		while (EMBERIX_VERSION[n] && EMBERIX_VERSION[n] != '-' && n < sizeof(want_public) - 1)
			n++;
		memcpy(want_public, EMBERIX_VERSION, n);
		want_public[n] = '\0';
		snprintf(want_label, sizeof(want_label), "%s ALPHA", want_public);
		CHECK(strcmp(emberix_version_public(), want_public) == 0);
		CHECK(strcmp(emberix_version_label(), want_label) == 0);
		CHECK(strchr(want_public, '-') == NULL);
		free(mb);
	}

	/* The watermark on the wallpaper. It is the mark, mid-flutter, in the middle of the free
	 * desktop, and it is drawn rather than blitted: the box it lands in, the flutter itself and
	 * the clearance from the version label are pinned here, because a watermark that sat on the
	 * label or stayed flat would look like a sticker. */
	{
		enum { WW = 800, WH = 480 };
		const uint32_t FLAT = 0xFF2A4A6Eu;   /* opaque: the blit honours the alpha byte */
		uint32_t *wb = malloc((size_t)WW * WH * 4);
		CHECK(wb != NULL);
		if (wb) {
			/* a flat wallpaper, so "not FLAT" means "the mark drew here" */
			static uint32_t flat[4 * 3];
			for (int i = 0; i < 4 * 3; i++)
				flat[i] = FLAT;
			struct image wi;
			wi.w = 4;
			wi.h = 3;
			wi.px = flat;
			wi.cap_px = 4 * 3;
			struct surface ws;
			surf_init(&ws, wb, WW, WH, WW);
			wm_init(WW, WH);
			wm_set_glass(false);
			wm_set_wallpaper(&wi);
			wm_set_clock("12:00");
			wm_render(&ws);

			int mx = 0, my = 0, ms = 0;
			CHECK(wm_desktop_mark_rect(WW, WH, &mx, &my, &ms));
			CHECK(ms > MARK_WAVE_MIN);        /* above the threshold, so it flutters */
			/* it is in the middle of the free desktop, not against an edge */
			int work_w = WW - wm_sidebar_width() - 8;
			int work_h = WH - wm_taskbar_height();
			CHECK(mx > 8 && my > 8);
			CHECK(mx + ms < work_w - 8 && my + ms < work_h - 8);
			CHECK(mx - (work_w - ms - mx) < 3);        /* centred, within a pixel */
			CHECK(my - (work_h - ms - my) < 3);
			/* clear of the version label in the bottom-right corner: the label is 32 px tall
			 * and sits 12 px above the taskbar */
			CHECK(my + ms < WH - wm_taskbar_height() - 32 - 12);

			int inside = 0;
			for (int py = my; py < my + ms; py++)
				for (int px = mx; px < mx + ms; px++)
					if (ws.px[(size_t)py * WW + px] != FLAT)
						inside++;
			CHECK(inside > 2000);             /* the cloth, the band and the word */
			/* and nothing of it lands outside its box */
			int outside = 0;
			for (int py = 0; py < WH - wm_taskbar_height() - 60; py++)
				for (int px = 0; px < work_w; px++)
					if ((px < mx || px >= mx + ms || py < my || py >= my + ms) &&
					    ws.px[(size_t)py * WW + px] != FLAT)
						outside++;
			if (outside) {
				int fx = -1, fy = -1;
				for (int py = 0; py < WH - wm_taskbar_height() - 60 && fy < 0; py++)
					for (int px = 0; px < work_w; px++)
						if ((px < mx || px >= mx + ms || py < my || py >= my + ms) &&
						    ws.px[(size_t)py * WW + px] != FLAT) {
							fx = px; fy = py;
							break;
						}
				fprintf(stderr, "DEBUG outside=%d at %d,%d mx=%d my=%d ms=%d work=%dx%d\n",
					outside, fx, fy, mx, my, ms, work_w, work_h);
			}
			CHECK(outside == 0);

			/* the flutter: the cloth's top edge moves from column to column, and the pole
			 * does not - it is one straight column, which is what pins the wave */
			int first = -1, last = -1, steps = 0;
			for (int px = mx + 2; px < mx + ms - 2; px++) {
				int top = -1;
				for (int py = my; py < my + ms; py++)
					if (ws.px[(size_t)py * WW + px] != FLAT) {
						top = py;
						break;
					}
				if (top < 0)
					continue;
				if (first < 0)
					first = top;
				else if (top != last)
					steps++;
				last = top;
			}
			CHECK(first > 0);
			CHECK(steps >= 4);                /* the edge is a wave, not a straight line */
			/* the pole is straight: the same top on the first few columns */
			int pole_top = -1, pole_moves = 0;
			for (int px = mx; px < mx + ms / 12 - 1; px++) {
				int top = -1;
				for (int py = my; py < my + ms; py++)
					if (ws.px[(size_t)py * WW + px] != FLAT) {
						top = py;
						break;
					}
				if (top < 0)
					continue;
				if (pole_top < 0)
					pole_top = top;
				else if (top != pole_top)
					pole_moves++;
			}
			CHECK(pole_top > 0);
			CHECK(pole_moves == 0);
			free(wb);
		}
	}

	/* ---------- a click says which window it was for ----------
	 * The owner id alone cannot tell two windows of one program apart, so the message carries the
	 * window. Two windows with the same owner, a click in the one underneath, and the hook must be
	 * told the id of the window that was actually clicked. */
	{
		struct wm_window *a = wm_open("hook a", 60, 80, 180, 120, 0x57494e33u, false);
		struct wm_window *b = wm_open("hook b", 300, 240, 180, 120, 0x57494e33u, false);
		CHECK(a != NULL && b != NULL);
		if (a && b) {
			int aid = a->id;
			hook_win = hook_owner = 0;
			wm_set_message_hook(test_hook);
			wm_mouse_buttons(a->x + a->w / 2, a->y + a->h / 2, true, false);
			wm_mouse_buttons(a->x + a->w / 2, a->y + a->h / 2, false, false);
			CHECK(hook_win == aid);
			CHECK(hook_owner == (int)0x57494e33u);
			wm_set_message_hook(0);
		}
	}

	/* ---------- a click focuses the window it lands in ----------
	 * The manager raises the window under the press, and wm_raise() is what sets the focus, so
	 * these checks are the whole rule: the window a person clicked is the one that has the
	 * keyboard, whichever way round they click. Compared by id, because raising moves the window
	 * to the top of the array and every pointer into it is stale from then on. */
	{
		struct wm_window *a = wm_open("focus a", 40, 60, 200, 140, 0, false);
		struct wm_window *b = wm_open("focus b", 300, 220, 200, 140, 0, false);
		CHECK(a != NULL && b != NULL);
		if (a && b) {
			int aid = a->id, bid = b->id;
			CHECK(wm_focused() && wm_focused()->id == bid);   /* the newest opens focused */
			wm_mouse_buttons(a->x + a->w / 2, a->y + a->h / 2, true, false);
			wm_mouse_buttons(a->x + a->w / 2, a->y + a->h / 2, false, false);
			CHECK(wm_focused() && wm_focused()->id == aid);
			struct wm_window *w = wm_find(bid);
			CHECK(w != NULL);
			if (w) {
				wm_mouse_buttons(w->x + w->w / 2, w->y + w->h / 2, true, false);
				wm_mouse_buttons(w->x + w->w / 2, w->y + w->h / 2, false, false);
				CHECK(wm_focused() && wm_focused()->id == bid);
			}
		}
	}

	/* ---------- a full window table refuses, and says which limit it hit ---------- */
	{
		int ids[WM_MAX_WINDOWS];
		int opened = 0;
		for (;;) {
			struct wm_window *w = wm_open("fill", 10, 10, 70, 70, 0, false);
			if (!w)
				break;
			ids[opened++] = w->id;
		}
		CHECK(opened <= WM_MAX_WINDOWS);
		host_log_last[0] = 0;
		CHECK(wm_open("overflow", 10, 10, 70, 70, 0, false) == NULL);
		CHECK(strstr(host_log_last, "no window left") != NULL);   /* not a silent NULL */
		for (int i = 0; i < opened; i++)
			wm_close(ids[i]);
	}

	free(fb);
	TEST_DONE();
}
