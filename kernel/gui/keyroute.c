/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "keyroute.h"
#include "apps.h"
#include "shell.h"
#include "startmenu.h"
#include "wm.h"
#include "../core/win32.h"
/* The console lives in the GUI's Spark side, which a host test of this file does not link:
 * weak, so a build without it simply has no console and every key goes to the windows. */
extern bool sparkgui_console_owned(void) __attribute__((weak));
extern bool sparkgui_console_key(uint8_t kind, uint32_t value) __attribute__((weak));

static enum gui_key to_gui_key(enum kbd_special k)
{
	switch (k) {
	case KBD_ENTER: return GUI_KEY_ENTER;
	case KBD_BACKSPACE: return GUI_KEY_BACKSPACE;
	case KBD_TAB: return GUI_KEY_TAB;
	case KBD_ESC: return GUI_KEY_ESC;
	case KBD_UP: return GUI_KEY_UP;
	case KBD_DOWN: return GUI_KEY_DOWN;
	case KBD_LEFT: return GUI_KEY_LEFT;
	case KBD_RIGHT: return GUI_KEY_RIGHT;
	case KBD_PAGEUP: return GUI_KEY_PAGEUP;
	case KBD_PAGEDOWN: return GUI_KEY_PAGEDOWN;
	case KBD_F1: return GUI_KEY_F1;
	case KBD_F2: return GUI_KEY_F2;
	case KBD_F3: return GUI_KEY_F3;
	case KBD_F4: return GUI_KEY_F4;
	case KBD_F5: return GUI_KEY_F5;
	case KBD_F6: return GUI_KEY_F6;
	case KBD_F7: return GUI_KEY_F7;
	case KBD_F8: return GUI_KEY_F8;
	case KBD_F9: return GUI_KEY_F9;
	case KBD_F11: return GUI_KEY_F11;
	case KBD_F12: return GUI_KEY_F12;
	default: return GUI_KEY_NONE;
	}
}

void keyroute_dispatch(struct kbd_event ev)
{
	/* Space arrives as a special key, but to an app it is just a character: the shell needs it
	 * to separate words, and the editor to type one. This is what made Space do nothing. It is
	 * turned into a character here, before anything routes on it - a console program owns the
	 * keyboard too, and it was getting the space as a special key because this happened below
	 * the console branch. */
	if (ev.special == KBD_SPACE) {
		ev.special = KBD_NONE;
		ev.ch = ' ';
	}
	struct wm_window *f = wm_focused();
	struct app *a = f ? apps_find_window(f->id) : NULL;
	/* A console program owns the screen and the keyboard while its own window is the focused
	 * one, which is what a text shell is. A console that is merely running in the background
	 * must not eat the keys meant for the window a person is typing in: a program started from
	 * the shell could not be typed into at all, because this branch took every character before
	 * the focused window was ever consulted. With nothing focused at all the console keeps the
	 * keys, so a machine whose focus is lost cannot lose its keyboard with it.
	 * F10 never reaches here: the desktop takes it first and leaves, so a console can never
	 * take the machine away from the person at it. */
	if (sparkgui_console_owned && sparkgui_console_owned() &&
	    (!f || (a && a->kind == APP_SHELL))) {
		if (ev.special == KBD_NONE && ev.ch)
			(void)sparkgui_console_key(1, (uint32_t)(unsigned char)ev.ch);
		else if (ev.special != KBD_NONE)
			(void)sparkgui_console_key(2, (uint32_t)ev.special);
		return;
	}
	/* Shift+Up/Down and Ctrl+Up/Down scroll, the way PageUp/PageDown do. A machine whose Page
	 * keys do not arrive as we expect still has a way to scroll, and plain Up/Down keep their
	 * meaning (history in the shell). */
	if ((ev.ctrl || ev.shift) && ev.special == KBD_UP) {
		ev.special = KBD_PAGEUP;
		ev.ctrl = false;
	} else if ((ev.ctrl || ev.shift) && ev.special == KBD_DOWN) {
		ev.special = KBD_PAGEDOWN;
		ev.ctrl = false;
	}
	/* the Windows key opens the Start menu, which is what it is for */
	if (ev.special == KBD_SUPER) {
		startmenu_open();
		return;
	}
	/* Tab belongs to the focused app (the shell completes a command with it). Ctrl+Tab and
	 * Alt+Tab are the window switcher, which is what Tab used to be. */
	if (ev.special == KBD_TAB && (ev.ctrl || ev.alt)) {
		wm_focus_next();
		return;
	}
	/* The Start menu is the shell's, not the user's: it takes the arrows, Enter and Escape
	 * while it is open, even though the keys stay with the window the user was typing in.
	 * Ordinary characters fall through to that window, because the menu has no search box. */
	if (startmenu_window() && startmenu_key(to_gui_key(ev.special)))
		return;
	if (f && f->id == contextmenu_window() && contextmenu_key(to_gui_key(ev.special)))
		return;
	if (!a) {
		/* a window a Win32 program opened has no app behind it: the character goes to its
		 * window procedure as WM_CHAR (Backspace and Return are characters too) */
		if (f && f->owner == WIN32_CUP_OWNER) {
			unsigned ch = ev.ch;
			if (ev.special == KBD_BACKSPACE)
				ch = 0x08;
			else if (ev.special == KBD_ENTER)
				ch = 0x0D;
			if (ch && (ev.special == KBD_NONE || ev.special == KBD_BACKSPACE ||
				   ev.special == KBD_ENTER))
				(void)win32_type(ch);
		}
		return;
	}
	enum gui_key k = to_gui_key(ev.special);
	if (a->kind == APP_SHELL) {
		if (ev.ctrl && ev.ch && (ev.ch == 'c' || ev.ch == 'C' || ev.ch == 'l' || ev.ch == 'L')) {
			shell_ctrl(ev.ch);
			return;
		}
		if (k != GUI_KEY_NONE)
			shell_special(k);
		else if (ev.special == KBD_NONE && ev.ch)
			shell_key(ev.ch);
		return;
	}
	if (k != GUI_KEY_NONE && app_special(a, k))
		return;
	if (ev.special == KBD_NONE && ev.ch) {
		if (ev.ctrl && (ev.ch == 's' || ev.ch == 'S'))
			(void)app_key(a, 19);          /* Ctrl+S saves in the editor */
		else
			(void)app_key(a, ev.ch);
	}
}
