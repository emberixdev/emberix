/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The desktop driven the way a person drives it: bytes in at the controller, windows out.
 *
 * Every bug the user found by booting had the same shape. The piece was right and nothing wired
 * it to the live path: Space decoded and was never dispatched, the mouse decoded and its port
 * was never enabled, a click reached the window manager and no window acted on it. Unit tests
 * over the pieces cannot see that, because the wire is the part that is missing.
 *
 * So this test sends the exact byte sequences the hardware sends - scancodes with their 0xE0
 * prefixes, three-byte and four-byte mouse packets with their sign bits and button bits - through
 * the same decoders and the same dispatch the desktop loop calls, and then checks what a person
 * would see: which window has the focus, where it is, whether it is still there, what the theme
 * is, whether a menu is open, and what the shell window says.
 *
 * The rule for adding to this file: every section declares itself with section(), main's last line
 * asserts that as many sections were entered as section_names[] declares, and a block that does not
 * declare itself is not covered - the count cannot miss what it was never told about.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/gui/kbd.h"
#include "../kernel/gui/keyroute.h"
#include "../kernel/gui/apps.h"
#include "../kernel/gui/shell.h"
#include "../kernel/gui/startmenu.h"
#include "../kernel/gui/theme.h"
#include "../kernel/gui/icons.h"
#include "../kernel/gui/wm.h"
#include "../kernel/gui/mouse.h"
#include "../kernel/gui/pointer.h"
#include "../kernel/fs/vfs.h"
#include "harness.h"

static struct kbd_state ks;
static struct mouse_state ms;

/* ---------- the keyboard's byte stream ---------- */

static void key(uint8_t sc)
{
	struct kbd_event ev;
	if (kbd_decode(&ks, sc, &ev))
		keyroute_dispatch(ev);
}

static void tap(uint8_t sc)
{
	key(sc);
	key((uint8_t)(sc | 0x80));
}

static void tap_ext(uint8_t sc)
{
	key(0xE0);
	key(sc);
	key(0xE0);
	key((uint8_t)(sc | 0x80));
}

/* ---------- the mouse's byte stream ---------- */

/* Every packet the test sends has to be consumed by the controller: a stream the decoder never
 * completed is a stream the hardware would not send, and the pointer would not move. The count
 * lives here and is asserted once per walk and once per click, so the summary shows the checks
 * that mean something instead of one line per packet - a real click failure has to be visible at
 * the top of the run, not one line among ten thousand. */
static unsigned pkt_unconsumed;

static void packets_ok(void)
{
	CHECK(pkt_unconsumed == 0);
	pkt_unconsumed = 0;
}

/* One packet exactly as the controller sends it: flags, X motion, Y motion. */
static void packet(int dx, int dy, bool left, bool right)
{
	uint8_t b[3];
	b[0] = (uint8_t)(0x08 | (left ? 0x01 : 0) | (right ? 0x02 : 0) |
			 (dx < 0 ? 0x10 : 0) | (dy < 0 ? 0x20 : 0));
	b[1] = (uint8_t)(dx & 0xFF);
	b[2] = (uint8_t)(dy & 0xFF);
	bool done = false;
	for (int i = 0; i < 3; i++)
		done = mouse_packet(&ms, b[i]) || done;
	if (!done)
		pkt_unconsumed++;
	(void)pointer_apply(&ms);
}

/* One four-byte packet with the wheel's byte: what an IntelliMouse sends. */
static void wheel_packet(int notches)
{
	uint8_t b[4] = { 0x08, 0x00, 0x00, (uint8_t)(notches & 0xFF) };
	bool done = false;
	for (int i = 0; i < 4; i++)
		done = mouse_packet(&ms, b[i]) || done;
	if (!done)
		pkt_unconsumed++;
	(void)pointer_apply(&ms);
	(void)pointer_wheel(&ms);
}

/* Walk the cursor to a point, one packet at a time, the way a hand does. At speed 1 a packet
 * moves the pointer at most one pixel, so the walk lands on the point exactly, and says so when
 * it cannot: a click test that means a pixel has to arrive on that pixel, not near it. */
static void move_to(int tx, int ty)
{
	for (int guard = 0; guard < 20000; guard++) {
		if (ms.x == tx && ms.y == ty) {
			packets_ok();
			return;
		}
		int sx = ms.x < tx ? 1 : (ms.x > tx ? -1 : 0);
		int sy = ms.y > ty ? 1 : (ms.y < ty ? -1 : 0);   /* the mouse's Y grows up */
		packet(sx, sy, ms.left, ms.right);
	}
	CHECK(!"the cursor never arrived");
	CHECK(ms.x == tx && ms.y == ty);
	packets_ok();
}

/* A point in a window's content, on the screen. Every click a test makes at a window goes through
 * this: the rectangle comes from wm_content_rect(), the one the window manager draws and hit-tests,
 * so a test never adds a title bar to a window that has none - which is how two menu clicks ended up
 * aimed below the row they meant. */
static void content_point(const struct wm_window *w, int cx, int cy, int *sx, int *sy)
{
	int x = 0, y = 0, cw = 0, ch = 0;
	wm_content_rect(w, &x, &y, &cw, &ch);
	*sx = x + cx;
	*sy = y + cy;
}

static void click_at(int x, int y)
{
	move_to(x, y);
	packet(0, 0, true, false);
	packet(0, 0, false, false);
	packets_ok();
}

static void right_click_at(int x, int y)
{
	move_to(x, y);
	packet(0, 0, false, true);
	packet(0, 0, false, false);
	packets_ok();
}

/* What the window manager posted to a program, if anything. */
static uint32_t msg_owner, msg_id;
static int msg_win;
static uint64_t msg_lparam;
static unsigned msg_count;

static void record_message(uint32_t owner, int win, uint32_t msg, uint64_t wparam,
			   uint64_t lparam)
{
	(void)wparam;
	msg_owner = owner;
	msg_win = win;
	msg_id = msg;
	msg_lparam = lparam;
	msg_count++;
}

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

/* An empty patch of desktop, so a right click is not landing on a window. */
static bool empty_spot(int *out_x, int *out_y)
{
	for (int y = 40; y < wm_screen_height() - WM_TASKBAR_H - 20; y += 8)
		for (int x = 40; x < wm_screen_width() - 40; x += 8)
			if (!wm_hit(x, y)) {
				*out_x = x;
				*out_y = y;
				return true;
			}
	return false;
}

/* The sections this file declares, in the order main() enters them, and how many it entered.
 * A run that skips one fails: a smaller number and a clean exit is exactly what a truncated run
 * looks like, and the count is the only thing that tells the two apart. */
static const char *const section_names[] = {
	"the Windows key opens the Start menu, and Enter runs a row",
	"the pointer drags the window on top by its title bar",
	"the close box closes the window it belongs to",
	"the taskbar brings a window back",
	"a right click on the desktop opens its menu",
	"the bar's own menu: one item, and it flips the lock",
	"a click in a program's window becomes a window message",
	"a click in Minesweeper uncovers the cell under the pointer",
	"the wheel scrolls the focused window's scrollback",
	"the speed setting slows the pointer without freezing it",
	"the glass and animation settings, typed at the shell",
};
#define SECTION_COUNT ((int)(sizeof(section_names) / sizeof(section_names[0])))
static int sections_entered;

static void section(int i)
{
	sections_entered++;
	if (i >= 0 && i < SECTION_COUNT)
		fprintf(stderr, "  [%d/%d] %s\n", sections_entered, SECTION_COUNT, section_names[i]);
}

int main(void)
{
	wm_init(800, 600);
	theme_init();
	icons_init();
	apps_init();
	kbd_state_init(&ks);
	mouse_init(&ms, 800, 600);
	/* Clicks run at speed 1. A click needs a one-pixel step, and the pointer at speed 6 does not
	 * have one: a one-count packet is 2 px and a three-count packet is 6. That is a property of
	 * the pointer, not a tolerance in the test, so the walk can demand an exact landing, and the
	 * speed section sets its own values when it tests the curve. */
	mouse_set_speed(&ms, 1);
	pointer_reset();
	/* the same two hooks the desktop sets: the Start button and a right click open the menus */
	wm_set_start_hook(startmenu_open);
	wm_set_context_hook(contextmenu_open);

	shell_start();
	int sh = shell_window();
	CHECK(sh != 0);
	unsigned base = wm_count();

	/* ---------- the Windows key opens the Start menu, and Enter runs a row ---------- */
	section(0);
	int focused_before = wm_focused() ? wm_focused()->id : 0;
	CHECK(focused_before != 0);
	tap_ext(0x5B);                                  /* the Super key, 0xE0 0x5B */
	CHECK(startmenu_active());
	CHECK(startmenu_window() != 0);
	/* the menu belongs to the shell: it opens without taking the keyboard from the window the
	 * user was typing in, and the Down/Enter taps below prove it still answers them */
	CHECK(wm_focused() && wm_focused()->id == focused_before);
	CHECK(wm_focused()->id != startmenu_window());
	/* every row of the menu has to fit inside it: the dialog's OK button and a height that
	 * forgot the title bar used to push the last rows off the bottom. */
	int mx = 0, my = 0, mw_ = 0, mh_ = 0;
	wm_content_rect(wm_find(startmenu_window()), &mx, &my, &mw_, &mh_);
	/* the two-pane menu is taller than the old one-column list */
	CHECK(mh_ >= 300);
	/* three rows down is Minesweeper */
	key(0xE0); key(0x50); key(0xE0); key((uint8_t)(0x50 | 0x80));   /* Down */
	key(0xE0); key(0x50); key(0xE0); key((uint8_t)(0x50 | 0x80));
	key(0xE0); key(0x50); key(0xE0); key((uint8_t)(0x50 | 0x80));
	tap(0x1C);                                      /* Enter */
	CHECK(!startmenu_active());
	CHECK(wm_count() == base + 1);                  /* a game window opened */

	/* the last row of the menu is reachable by clicking it: it closes the menu */
	tap_ext(0x5B);
	CHECK(startmenu_active());
	struct wm_window *mw = wm_find(startmenu_window());
	CHECK(mw != NULL);
	wm_content_rect(mw, &mx, &my, &mw_, &mh_);
	CHECK(mh_ >= 8 * 22);
	click_at(mx + 20, my + 7 * 22 + 5);              /* the last row, with the mouse */
	CHECK(!startmenu_active());

	/* Escape closes the menu without running anything */
	tap_ext(0x5B);
	CHECK(startmenu_active());
	tap(0x01);                                      /* Escape */
	CHECK(!startmenu_active());
	/* the click above may have run a row, so the count only ever grows */
	CHECK(wm_count() >= base + 1);
	/* Whatever those rows opened is closed here. The sections below then assert against a
	 * desktop they set up rather than one this section left behind - a leftover game window
	 * held the focus through the menu checks and made them fail for the wrong reason. */
	while (wm_count() > base) {
		int extra = wm_at(wm_count() - 1)->id;
		wm_close(extra);
		apps_window_closed(extra);
	}
	CHECK(wm_count() == base);

	/* ---------- the pointer drags the window on top by its title bar ---------- */
	section(1);
	struct wm_window *top = wm_at(wm_count() - 1);
	CHECK(top != NULL);
	int top_id = top->id;
	int wx = top->x, wy = top->y;
	int grab_x = wx + top->w / 2, grab_y = wy + WM_BORDER + WM_TITLE_H / 2;
	move_to(grab_x, grab_y);
	CHECK(ms.x == grab_x || ms.x == grab_x - 1 || ms.x == grab_x + 1);
	CHECK(wm_hit(grab_x, grab_y) && wm_hit(grab_x, grab_y)->id == top_id);
	packet(0, 0, true, false);                      /* press on the title bar */
	CHECK(wm_dragging());
	move_to(grab_x + 40, grab_y + 30);              /* a drag */
	packet(0, 0, false, false);                     /* release */
	CHECK(!wm_dragging());
	top = wm_find(top_id);
	CHECK(top != NULL);
	CHECK(top->x != wx || top->y != wy);
	CHECK(wm_focused() && wm_focused()->id == top_id);

	/* ---------- the close box closes the window it belongs to ---------- */
	section(2);
	int box_w = WM_TITLE_H - 4;
	int cx = top->x + top->w - WM_BORDER - WM_PAD - box_w / 2;
	int cy = top->y + WM_BORDER + 2 + (WM_TITLE_H - 4) / 2;
	click_at(cx, cy);
	CHECK(wm_find(top_id) == NULL);

	/* ---------- the taskbar brings a window back ---------- */
	section(3);
	shell_start();
	int sh2 = shell_window();
	CHECK(sh2 != 0);
	struct wm_window *other = wm_at(0);
	CHECK(other != NULL);
	int other_id = other->id;
	int bar_y = wm_screen_height() - WM_TASKBAR_H;
	int bx0 = 0, bw0 = 0;
	CHECK(wm_task_button_rect(0, &bx0, &bw0));
	click_at(bx0 + bw0 / 2, bar_y + WM_TASKBAR_H / 2);
	CHECK(wm_focused() != NULL);
	CHECK(wm_focused()->id == other_id);

	/* ---------- a right click on the desktop opens its menu ---------- */
	section(4);
	int px = 0, py = 0;
	CHECK(empty_spot(&px, &py));
	unsigned before_theme = theme_current_index();
	unsigned themes = theme_count();
	right_click_at(px, py);
	CHECK(contextmenu_active());
	CHECK(contextmenu_window() != 0);
	contextmenu_key(GUI_KEY_DOWN);                  /* New shell -> Next theme */
	contextmenu_key(GUI_KEY_ENTER);
	CHECK(!contextmenu_active());
	if (themes > 1)
		CHECK(theme_current_index() != before_theme);

	/* the context menu's own click path: open it and click its first row */
	right_click_at(px, py);
	CHECK(contextmenu_active());
	struct wm_window *cm = wm_find(contextmenu_window());
	CHECK(cm != NULL);
	/* a menu has no title bar: its content is its whole rect, and row 0 of the desktop menu
	 * is 'New shell'. The click is aimed at that row, not a title bar down from it. */
	{ int sx = 0, sy = 0; content_point(cm, 40, 8, &sx, &sy); click_at(sx, sy); }
	CHECK(!contextmenu_active());
	CHECK(shell_window() != 0);
	CHECK(wm_focused() && wm_focused()->id == shell_window());

	/* ---------- the bar's own menu: one item, and it flips the lock ---------- */
	section(5);
	bool lock0 = wm_taskbar_locked();
	int sbx = 0, sby = 0, sbw = 0, sbh = 0;
	wm_taskbar_rect(&sbx, &sby, &sbw, &sbh);
	contextmenu_open_taskbar(sbx + sbw / 2, sby + 2);
	CHECK(contextmenu_active());
	struct wm_window *bm = wm_find(contextmenu_window());
	CHECK(bm != NULL);
	/* it opens away from the bar: above it when the bar is at the bottom */
	CHECK(bm->y + bm->h <= sby + 1);
	{ int sx = 0, sy = 0; content_point(bm, 40, 14, &sx, &sy); click_at(sx, sy); }
	CHECK(!contextmenu_active());
	CHECK(wm_taskbar_locked() != lock0);
	wm_taskbar_set_locked(lock0);                   /* leave the bar as the rest of the test found it */

	/* ---------- a click in a program's window becomes a window message ---------- */
	section(6);
	wm_set_message_hook(record_message);
	struct wm_window *pw = wm_open("Program window", 40, 40, 240, 160, 7, false);
	CHECK(pw != NULL);
	int pid = pw->id;
	msg_owner = 0;
	msg_win = 0;
	msg_id = 0;
	msg_count = 0;
	int qx = 0, qy = 0, qw = 0, qh = 0;
	wm_content_rect(wm_find(pid), &qx, &qy, &qw, &qh);
	click_at(qx + 10, qy + 6);
	/* where the pointer came to rest: the walk lands on the point it was given, so this is the
	 * point the click asked for and the message has to carry exactly that */
	int at_x = ms.x, at_y = ms.y;
	CHECK(at_x == qx + 10 && at_y == qy + 6);
	CHECK(msg_count == 1);
	CHECK(msg_owner == 7);                           /* the Cup id the window belongs to */
	CHECK(msg_win == pid);                           /* and the window, not just its program */
	CHECK(msg_id == WM_MSG_LBUTTONDOWN);
	CHECK((int)(msg_lparam & 0xFFFFu) == at_x - qx); /* the click, in content coordinates */
	CHECK((int)(msg_lparam >> 16) == at_y - qy);

	/* a window the kernel owns posts nothing: there is no program to tell */
	wm_set_message_hook(record_message);
	msg_count = 0;
	struct wm_window *kw = wm_find(shell_window());
	CHECK(kw != NULL);
	wm_content_rect(kw, &qx, &qy, &qw, &qh);
	click_at(qx + 8, qy + 5);
	CHECK(msg_count == 0);
	wm_close(pid);

	/* ---------- a click in Minesweeper uncovers the cell under the pointer ---------- */
	section(7);
	/* The window draws the board centred under its status line; the test works out the same
	 * geometry the renderer uses, clicks the middle of one cell, and checks that the game
	 * acted on that cell and not another. This is the whole path: PS/2 packet -> pointer ->
	 * hit test -> the window's click hook -> the game's board -> a new pixel. */
	struct app *gm = app_open_game(GAME_MINES);
	CHECK(gm != NULL);
	if (gm) {
		int gx = 0, gy = 0, gw = 0, gh = 0;
		wm_content_rect(wm_find(gm->win), &gx, &gy, &gw, &gh);
		int top = WM_LINE_H + 2;
		if (gh - top < 8)
			top = 0;
		int bh = gh - top;
		int cell = (gw < bh ? gw : bh) / MINE_W;
		if (cell > 34)
			cell = 34;
		if (cell < 6)
			cell = 6;
		int ox = gx + (gw - cell * MINE_W) / 2;
		int oy = gy + top + (bh - cell * MINE_H) / 2;
		int want_x = 2, want_y = 3;
		click_at(ox + want_x * cell + cell / 2, oy + want_y * cell + cell / 2);
		CHECK(gm->game.cx == want_x);
		CHECK(gm->game.cy == want_y);
		CHECK(gm->game.open[want_y][want_x]);
		CHECK(gm->game.opened >= 1);
		CHECK(!gm->game.dead);                  /* the first reveal is always safe */

		/* a second click acts on the cell it lands on, not on the first one */
		int bx = -1, by = -1;
		for (int y = 0; y < MINE_H && bx < 0; y++)
			for (int x = 0; x < MINE_W && bx < 0; x++)
				if (!gm->game.open[y][x] && !gm->game.flag[y][x]) {
					bx = x;
					by = y;
				}
		CHECK(bx >= 0 && by >= 0);
		unsigned opened = gm->game.opened;
		click_at(ox + bx * cell + cell / 2, oy + by * cell + cell / 2);
		CHECK(gm->game.cx == bx && gm->game.cy == by);
		CHECK(gm->game.dead || gm->game.opened > opened);

		/* Lights Out: a click flips that cell and its neighbours, so the board changes */
		struct app *lo = app_open_game(GAME_LIGHTS);
		CHECK(lo != NULL);
		if (lo) {
			int lx = 0, ly = 0, lw = 0, lh = 0;
			wm_content_rect(wm_find(lo->win), &lx, &ly, &lw, &lh);
			int ltop = WM_LINE_H + 2;
			if (lh - ltop < 8)
				ltop = 0;
			int lbh = lh - ltop;
			int lcell = (lw < lbh ? lw : lbh) / LIGHTS_W;
			if (lcell > 48)
				lcell = 48;
			if (lcell < 8)
				lcell = 8;
			int lox = lx + (lw - lcell * LIGHTS_W) / 2;
			int loy = ly + ltop + (lbh - lcell * LIGHTS_H) / 2;
			unsigned moves = lo->game.moves;
			click_at(lox + lcell / 2, loy + lcell / 2);
			CHECK(lo->game.moves == moves + 1);
			CHECK(lo->game.cx == 0 && lo->game.cy == 0);
			wm_close(lo->win);
			apps_window_closed(lo->win);
		}
		wm_close(gm->win);
		apps_window_closed(gm->win);
	}
	wm_set_message_hook(NULL);

	/* ---------- the wheel scrolls the focused window's scrollback ---------- */
	section(8);
	shell_start();
	int sh3 = shell_window();
	CHECK(sh3 != 0);
	struct wm_window *s3 = wm_find(sh3);
	CHECK(s3 != NULL);
	for (int i = 0; i < 60; i++) {
		char line[32];
		snprintf(line, sizeof(line), "scroll line %d", i);
		wm_write_line(s3, line);
	}
	CHECK(win_has(sh3, "scroll line 59"));
	mouse_set_wheel(&ms, true);
	unsigned first_before = wm_find(sh3)->first;
	wheel_packet(1);                                /* one notch up */
	CHECK(wm_find(sh3)->first < first_before || first_before == 0);
	mouse_set_wheel(&ms, false);

	/* ---------- the speed setting slows the pointer without freezing it ---------- */
	section(9);
	mouse_set_speed(&ms, 1);                        /* the walk needs the one-pixel step */
	move_to(10, 500);
	int x0 = ms.x;
	mouse_set_speed(&ms, 1);
	for (int i = 0; i < 12; i++)
		packet(1, 0, false, false);
	packets_ok();
	int slow = ms.x - x0;
	CHECK(slow >= 2);                               /* it moved: it is not frozen */
	CHECK(slow <= 6);
	move_to(10, 500);
	int x1 = ms.x;
	mouse_set_speed(&ms, 10);
	for (int i = 0; i < 12; i++)
		packet(1, 0, false, false);
	packets_ok();
	int fast = ms.x - x1;
	CHECK(fast > slow * 4);                         /* and the setting is felt */
	/* The curve itself, asserted where it belongs. At speed 6 a one-count packet is 2 px and a
	 * three-count packet is 6 px, so the acceleration is covered here rather than being assumed
	 * by a click that needs to land on one pixel. */
	mouse_set_speed(&ms, 6);
	{
		int x6 = ms.x;
		packet(1, 0, false, false);
		packets_ok();
		CHECK(ms.x - x6 == 2);                  /* one count, 2 px */
		x6 = ms.x;
		packet(3, 0, false, false);
		packets_ok();
		CHECK(ms.x - x6 == 6);                  /* three counts, 6 px */
	}
	mouse_set_speed(&ms, 1);                        /* back to the speed clicks need */

	/* ---------- the glass and animation settings, typed at the shell ---------- */
	section(10);
	{
		int sh4 = shell_window();
		CHECK(sh4 != 0);
		wm_raise(sh4);
		CHECK(wm_focused() && wm_focused()->id == sh4);
		const char *say = "glass off";
		for (const char *p = say; *p; p++)
			shell_key(*p);
		shell_special(GUI_KEY_ENTER);
		CHECK(!wm_glass());                       /* the setting reached the manager */
		say = "glass on";
		for (const char *p = say; *p; p++)
			shell_key(*p);
		shell_special(GUI_KEY_ENTER);
		CHECK(wm_glass());
		say = "anim on";
		for (const char *p = say; *p; p++)
			shell_key(*p);
		shell_special(GUI_KEY_ENTER);
		CHECK(wm_animations());
		say = "anim off";
		for (const char *p = say; *p; p++)
			shell_key(*p);
		shell_special(GUI_KEY_ENTER);
		CHECK(!wm_animations());
	}

	printf("test_e2e: %u windows, theme %s\n", wm_count(), theme_current()->name);
	/* The checks above count. Without this the test printed its failures and returned 0, so
	 * the suite called a red end-to-end run green - which is how a broken bar menu survived
	 * a whole green suite after the 0.6.0-m1 cut. */
	CHECK(sections_entered == SECTION_COUNT);
	printf("  %d of %d sections\n", sections_entered, SECTION_COUNT);
	TEST_DONE();
}
