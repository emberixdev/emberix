/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The whole key path, from scancode to the character a window receives.
 *
 * The lesson from the boot where Space and Tab did nothing was that testing the decoder proves
 * nothing about the wiring. So this test sends the exact byte sequences a real keyboard sends -
 * make, break, and the 0xE0 prefixes - through kbd_decode() and keyroute_dispatch(), and then
 * reads what the shell window actually contains.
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
#include "../kernel/fs/vfs.h"
#include "harness.h"

static struct kbd_state ks;

/* The console's Spark side is not linked into a host test. These stand in for it, so the rule
 * about who owns the keyboard can be exercised here as well as in a boot. */
static bool fake_console_owned;
static int console_keys;
bool sparkgui_console_owned(void) { return fake_console_owned; }
bool sparkgui_console_key(uint8_t kind, uint32_t value)
{
	(void)kind; (void)value;
	console_keys++;
	return true;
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

/* One scancode, exactly as the controller delivers it, all the way to the window. */
static void key(uint8_t sc)
{
	struct kbd_event ev;
	if (kbd_decode(&ks, sc, &ev))
		keyroute_dispatch(ev);
}

/* A whole key: make then break. */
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

int main(void)
{
	wm_init(800, 600);
	theme_init();
	icons_init();
	apps_init();
	kbd_state_init(&ks);
	shell_start();
	int sh = shell_window();
	CHECK(sh != 0);
	CHECK(wm_focused() && wm_focused()->id == sh);

	/* letters, exactly as the keyboard sends them */
	tap(0x1E);                              /* a */
	tap(0x30);                              /* b */
	tap(0x39);                              /* Space, which used to do nothing */
	tap(0x2E);                              /* c */
	CHECK(win_has(sh, "ab c"));

	/* Shift: held down, a letter, released. Both Shift keys work. */
	key(0x2A);                              /* left Shift down */
	tap(0x1E);                              /* a -> A */
	key(0x2A | 0x80);
	CHECK(win_has(sh, "ab cA"));
	key(0x36);                              /* right Shift down */
	tap(0x2C);                              /* z -> Z */
	key(0x36 | 0x80);
	CHECK(win_has(sh, "ab cAZ"));
	/* and a shifted symbol */
	key(0x2A);
	tap(0x02);                              /* 1 -> ! */
	key(0x2A | 0x80);
	CHECK(win_has(sh, "ab cAZ!"));

	/* Caps Lock toggles letters only: a digit stays a digit */
	tap(0x3A);                              /* Caps on */
	tap(0x1F);                              /* s -> S */
	tap(0x03);                              /* 2 stays 2 */
	tap(0x3A);                              /* Caps off */
	tap(0x1F);                              /* s -> s */
	CHECK(win_has(sh, "S2s"));

	/* Enter runs the line: the shell's prompt comes back */
	tap(0x1C);
	CHECK(win_has(sh, "hearth> "));

	/* Backspace deletes one character */
	tap(0x1E);
	tap(0x1E);
	tap(0x0E);
	CHECK(win_has(sh, "hearth> a"));

	/* Ctrl+C throws the line away */
	key(0x1D);                              /* left Ctrl down */
	tap(0x2E);                              /* c */
	key(0x1D | 0x80);
	{
		/* the last line is the one being typed, and Ctrl+C must leave it empty */
		struct wm_window *w = wm_find(sh);
		CHECK(w && w->lines > 0);
		CHECK(w && !strstr(w->line[w->lines - 1], " a"));
	}

	/* the function keys reach the desktop as keys and do not break anything */
	for (uint8_t f = 0x3B; f <= 0x44; f++)
		tap(f);
	tap(0x57);                              /* F11 */
	tap(0x58);                              /* F12 */
	CHECK(apps_count() >= 1);

	/* Tab is delivered to the shell: with "hel" typed it completes to "help" */
	tap(0x23);                              /* h */
	tap(0x12);                              /* e */
	tap(0x26);                              /* l */
	tap(0x0F);                              /* Tab */
	tap(0x0E);                              /* Backspace: drop the space Tab added */
	CHECK(win_has(sh, "hearth> help"));
	tap(0x1C);                              /* Enter: the help screen */
	CHECK(win_has(sh, "Commands (Tab"));

	/* The Windows key opens the Start menu. The menu belongs to the shell, so it does NOT take
	 * the keyboard: the window the user was typing in keeps it, and the menu still answers the
	 * arrows, Enter and Escape - which is what the taps below prove. */
	int focused_before_menu = wm_focused() ? wm_focused()->id : 0;
	CHECK(focused_before_menu > 0);
	tap_ext(0x5B);
	CHECK(startmenu_active());
	int mw = startmenu_window();
	CHECK(mw != 0);
	CHECK(wm_focused() && wm_focused()->id == focused_before_menu);
	CHECK(wm_focused()->id != mw);
	CHECK(win_has(sh, "Commands"));         /* the shell is still there behind it */
	key(0xE0);                              /* PageDown is not Down: the menu ignores it */
	key(0x51);
	key(0xE0);
	key(0x51 | 0x80);
	tap(0x50);                              /* Down: Files */
	tap(0x48);                              /* Up: back to the shell */
	tap(0x1C);                              /* Enter: open the shell from the menu */
	CHECK(!startmenu_active());

	/* Escape closes the menu too */
	tap_ext(0x5B);
	CHECK(startmenu_active());
	tap(0x01);                              /* Esc */
	CHECK(!startmenu_active());

	/* Alt+Tab switches windows; Ctrl+Tab does the same. There are two windows open by now
	 * (the shell and the one the menu opened), so focus has somewhere to go. */
	(void)app_open_files(vfs_find("/System"));
	CHECK(apps_count() >= 2);
	int before = wm_focused()->id;
	key(0x38);                              /* left Alt down */
	tap(0x0F);                              /* Tab */
	key(0x38 | 0x80);
	CHECK(wm_focused()->id != before);
	before = wm_focused()->id;
	key(0x1D);
	tap(0x0F);
	key(0x1D | 0x80);
	CHECK(wm_focused()->id != before);

	/* ---------- Shift+Up and Ctrl+Down scroll, the way PageUp/PageDown do ---------- */
	sh = shell_window();                    /* the shell window that is actually the shell */
	wm_raise(sh);
	{
		struct wm_window *w = wm_find(sh);
		CHECK(w != NULL);
		for (int i = 0; i < 60; i++) {
			char line[32];
			snprintf(line, sizeof(line), "scroll %d", i);
			wm_write_line(w, line);
		}
		wm_scroll_end(w);
		wm_scroll_end(w);
		unsigned f0 = wm_find(sh)->first;
		CHECK(f0 > 0);                          /* the buffer scrolled to the newest line */
		key(0x2A);                              /* Shift down */
		key(0xE0); key(0x48);                   /* Up, extended */
		key(0xE0); key(0xC8);
		key(0xAA);                              /* Shift up */
		unsigned f1 = wm_find(sh)->first;
		CHECK(f1 < f0);                         /* it scrolled back */
		key(0x1D);                              /* Ctrl down */
		key(0xE0); key(0x50);                   /* Down, extended */
		key(0xE0); key(0xD0);
		key(0x9D);                              /* Ctrl up */
		CHECK(wm_find(sh)->first > f1);          /* and forward again */
	}

	/* A whole line with spaces in it: the space is a character, not a submit. The assertion is
	 * the finished line and its output, not "a space was appended" - the weak form passes while
	 * a submit still fires, which is the shape of the bug this is here to catch. */
	tap(0x1C);                              /* Enter, to clear the line */
	tap(0x12); tap(0x2E); tap(0x23); tap(0x18);   /* echo */
	tap(0x39);                              /* Space */
	tap(0x23); tap(0x12); tap(0x26); tap(0x26); tap(0x18);   /* hello */
	tap(0x39);                              /* Space */
	tap(0x11); tap(0x18); tap(0x13); tap(0x26); tap(0x20);   /* world */
	tap(0x1C);                              /* Enter */
	CHECK(win_has(sh, "hello world"));

	/* ---------- the console owns the keyboard only while its window is the focused one ----------
	 * The bug this covers: a program started from the shell could not be typed into at all,
	 * because the console branch took every character before the focused window was consulted.
	 * The two checks below are the two halves of the rule - the console keeps the keys while it
	 * is the focused window, and gives them up when another window has the focus. */
	fake_console_owned = true;
	for (int i = 0; i < 8 && (!wm_focused() || wm_focused()->id != sh); i++)
		wm_focus_next();
	CHECK(wm_focused() && wm_focused()->id == sh);
	{
		int before_console = console_keys;
		tap(0x1E);                              /* a */
		CHECK(console_keys > before_console);    /* the focused console still gets it */
	}
	(void)app_open_files(vfs_find("/System"));
	CHECK(apps_count() >= 2);
	for (int i = 0; i < 8 && (!wm_focused() || wm_focused()->id == sh); i++)
		wm_focus_next();
	CHECK(wm_focused() && wm_focused()->id != sh);
	{
		int before_console = console_keys;
		tap(0x1E);                              /* a */
		CHECK(console_keys == before_console);   /* a background console does not eat it */
	}
	fake_console_owned = false;

	TEST_DONE();
}
