/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The key decoder, against the scancode set 1 table.
 *
 * The whole map is checked by feeding scancodes: every letter, the shifted row, the modifiers
 * (press and release), Caps Lock, the extended prefix that turns the keypad into arrows, and
 * the function keys the desktop uses to leave.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/gui/kbd.h"
#include "harness.h"

static struct kbd_state st;
static struct kbd_event ev;

static char one(uint8_t sc)
{
	ev.ch = 0;
	ev.special = KBD_NONE;
	CHECK(kbd_decode(&st, sc, &ev));
	return ev.ch;
}

int main(void)
{
	kbd_state_init(&st);
	CHECK(!st.shift && !st.ctrl && !st.caps);

	/* the letters, unshifted and shifted */
	CHECK(one(0x1E) == 'a');
	CHECK(one(0x32) == 'm');
	CHECK(one(0x2C) == 'z');
	CHECK(kbd_decode(&st, 0x2A, &ev) == false);      /* left shift down: no event */
	CHECK(st.shift);
	CHECK(one(0x1E) == 'A');
	CHECK(one(0x02) == '!');
	CHECK(one(0x0B) == ')');
	CHECK(one(0x0C) == '_');
	CHECK(one(0x27) == ':');
	CHECK(kbd_decode(&st, 0xAA, &ev) == false);      /* left shift up */
	CHECK(!st.shift);
	CHECK(one(0x1E) == 'a');

	/* Caps Lock flips the letters and nothing else */
	CHECK(kbd_decode(&st, 0x3A, &ev) == false);
	CHECK(st.caps);
	CHECK(one(0x1E) == 'A');
	CHECK(one(0x02) == '1');
	CHECK(kbd_decode(&st, 0x2A, &ev) == false);
	CHECK(one(0x1E) == 'a');                         /* shift undoes caps */
	CHECK(kbd_decode(&st, 0xAA, &ev) == false);
	CHECK(kbd_decode(&st, 0x3A, &ev) == false);      /* caps off again */
	CHECK(!st.caps);
	CHECK(one(0x1E) == 'a');

	/* Ctrl, which the editor uses for Ctrl+S */
	CHECK(kbd_decode(&st, 0x1D, &ev) == false);
	CHECK(st.ctrl);
	CHECK(kbd_decode(&st, 0x1F, &ev));
	CHECK(ev.ch == 's' && ev.ctrl);
	CHECK(kbd_decode(&st, 0x9D, &ev) == false);
	CHECK(!st.ctrl);

	/* the keys that are not characters */
	CHECK(kbd_decode(&st, 0x1C, &ev) && ev.special == KBD_ENTER);
	CHECK(kbd_decode(&st, 0x0E, &ev) && ev.special == KBD_BACKSPACE);
	CHECK(kbd_decode(&st, 0x0F, &ev) && ev.special == KBD_TAB);
	CHECK(kbd_decode(&st, 0x01, &ev) && ev.special == KBD_ESC);
	CHECK(kbd_decode(&st, 0x39, &ev) && ev.special == KBD_SPACE && ev.ch == ' ');
	CHECK(kbd_decode(&st, 0x44, &ev) && ev.special == KBD_F10);
	CHECK(kbd_decode(&st, 0x3B, &ev) && ev.special == KBD_F1);
	CHECK(kbd_decode(&st, 0x58, &ev) && ev.special == KBD_F12);

	/* the extended prefix: the keypad cluster becomes arrows and navigation */
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(st.extended);
	CHECK(kbd_decode(&st, 0x48, &ev) && ev.special == KBD_UP);
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x50, &ev) && ev.special == KBD_DOWN);
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x4B, &ev) && ev.special == KBD_LEFT);
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x4D, &ev) && ev.special == KBD_RIGHT);
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x53, &ev) && ev.special == KBD_DELETE);
	/* the prefix is used up: the next plain key is a plain key again */
	CHECK(!st.extended);
	CHECK(one(0x1E) == 'a');
	/* the same code without the prefix is a keypad digit */
	CHECK(one(0x48) == '8');

	/* releases of ordinary keys produce nothing */
	CHECK(kbd_decode(&st, 0x9E, &ev) == false);

	/* names, for the boot log and the docs */
	CHECK_STR(kbd_special_name(KBD_ENTER), "Enter");
	CHECK_STR(kbd_special_name(KBD_F10), "F10");
	CHECK_STR(kbd_special_name(KBD_NONE), "none");

	/* a bad argument is refused, not crashed into */
	CHECK(!kbd_decode(NULL, 0x1E, &ev));
	CHECK(!kbd_decode(&st, 0x1E, NULL));

	/*
	 * The right-hand modifiers arrive behind the 0xE0 prefix, and their releases used to be
	 * dropped: pressing the right Ctrl left Ctrl down for the rest of the session. Press and
	 * release each one and check the state comes back.
	 */
	kbd_state_init(&st);
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x1D, &ev) == false);     /* right Ctrl down */
	CHECK(st.ctrl);
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x9D, &ev) == false);     /* right Ctrl up */
	CHECK(!st.ctrl);
	CHECK(kbd_decode(&st, 0x36, &ev) == false);     /* right Shift down */
	CHECK(st.shift);
	CHECK(one(0x1E) == 'A');
	CHECK(kbd_decode(&st, 0xB6, &ev) == false);     /* right Shift up */
	CHECK(!st.shift);
	CHECK(one(0x1E) == 'a');
	/* the extended form of the same keys */
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x36, &ev) == false);
	CHECK(st.shift);
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0xB6, &ev) == false);
	CHECK(!st.shift);

	/* one Shift up while the other is held keeps Shift down, and the same for Ctrl */
	CHECK(kbd_decode(&st, 0x2A, &ev) == false);     /* left Shift down */
	CHECK(kbd_decode(&st, 0x36, &ev) == false);     /* right Shift down */
	CHECK(kbd_decode(&st, 0xB6, &ev) == false);     /* right Shift up */
	CHECK(st.shift);
	CHECK(one(0x1E) == 'A');
	CHECK(kbd_decode(&st, 0xAA, &ev) == false);     /* left Shift up */
	CHECK(!st.shift);
	CHECK(kbd_decode(&st, 0x1D, &ev) == false);     /* left Ctrl down */
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x1D, &ev) == false);     /* right Ctrl down */
	CHECK(kbd_decode(&st, 0xE0, &ev) == false);
	CHECK(kbd_decode(&st, 0x9D, &ev) == false);     /* right Ctrl up */
	CHECK(st.ctrl);
	CHECK(kbd_decode(&st, 0x1F, &ev) && ev.ctrl && ev.ch == 's');
	CHECK(kbd_decode(&st, 0x9D, &ev) == false);     /* left Ctrl up */
	CHECK(!st.ctrl);

	/* every key, pressed and released, leaves the modifiers as it found them */
	for (unsigned sc = 0; sc < 0x80; sc++) {
		/* Caps Lock latches; the prefixes are not keys, and 0x60/0x61 released are the
		 * prefix bytes themselves (0xE0, 0xE1), so they are not a press/release pair. */
		if (sc == 0x3A || sc == 0xE0 || sc == 0xE1 || sc == 0x60 || sc == 0x61)
			continue;
		bool s0 = st.shift, c0 = st.ctrl;
		struct kbd_event e;
		kbd_decode(&st, (uint8_t)sc, &e);
		kbd_decode(&st, (uint8_t)(sc | 0x80), &e);
		CHECK(st.shift == s0 && st.ctrl == c0);
		CHECK(!st.extended);
		kbd_decode(&st, 0xE0, &e);
		kbd_decode(&st, (uint8_t)sc, &e);
		kbd_decode(&st, 0xE0, &e);
		kbd_decode(&st, (uint8_t)(sc | 0x80), &e);
		CHECK(st.shift == s0 && st.ctrl == c0);
		CHECK(!st.extended);
	}

	/* ---------- every printable key produces its character ----------
	 * The report was "space and tab do nothing": letters typed and the keys that are not
	 * letters were lost on the way. This walks the whole set-1 table that has a character, so
	 * a gap in the table fails here instead of on a screen. */
	struct kbd_state ps;
	struct kbd_event pe;
	kbd_state_init(&ps);
	const struct { uint8_t sc; char ch; } printable[] = {
		{ 0x02, '1' }, { 0x03, '2' }, { 0x04, '3' }, { 0x05, '4' }, { 0x06, '5' },
		{ 0x07, '6' }, { 0x08, '7' }, { 0x09, '8' }, { 0x0A, '9' }, { 0x0B, '0' },
		{ 0x0C, '-' }, { 0x0D, '=' }, { 0x10, 'q' }, { 0x11, 'w' }, { 0x12, 'e' },
		{ 0x13, 'r' }, { 0x14, 't' }, { 0x15, 'y' }, { 0x16, 'u' }, { 0x17, 'i' },
		{ 0x18, 'o' }, { 0x19, 'p' }, { 0x1A, '[' }, { 0x1B, ']' }, { 0x1E, 'a' },
		{ 0x1F, 's' }, { 0x20, 'd' }, { 0x21, 'f' }, { 0x22, 'g' }, { 0x23, 'h' },
		{ 0x24, 'j' }, { 0x25, 'k' }, { 0x26, 'l' }, { 0x27, ';' }, { 0x28, '\'' },
		{ 0x29, '`' }, { 0x2B, '\\' }, { 0x2C, 'z' }, { 0x2D, 'x' }, { 0x2E, 'c' },
		{ 0x2F, 'v' }, { 0x30, 'b' }, { 0x31, 'n' }, { 0x32, 'm' }, { 0x33, ',' },
		{ 0x34, '.' }, { 0x35, '/' },
	};
	for (unsigned i = 0; i < sizeof(printable) / sizeof(printable[0]); i++) {
		CHECK(kbd_decode(&ps, printable[i].sc, &pe));
		CHECK(pe.special == KBD_NONE);
		CHECK(pe.ch == printable[i].ch);
		(void)kbd_decode(&ps, (uint8_t)(printable[i].sc | 0x80), &pe);
	}
	CHECK(kbd_decode(&ps, 0x39, &pe) && pe.special == KBD_SPACE && pe.ch == ' ');
	CHECK(kbd_decode(&ps, 0x0F, &pe) && pe.special == KBD_TAB);
	CHECK(kbd_decode(&ps, 0x1C, &pe) && pe.special == KBD_ENTER);
	CHECK(kbd_decode(&ps, 0x0E, &pe) && pe.special == KBD_BACKSPACE);
	CHECK(kbd_decode(&ps, 0x01, &pe) && pe.special == KBD_ESC);
	CHECK(!kbd_decode(&ps, 0xE0, &pe));
	CHECK(kbd_decode(&ps, 0x49, &pe) && pe.special == KBD_PAGEUP);
	CHECK(!kbd_decode(&ps, 0xE0, &pe));
	CHECK(kbd_decode(&ps, 0x51, &pe) && pe.special == KBD_PAGEDOWN);
	kbd_state_init(&ps);
	(void)kbd_decode(&ps, 0x2A, &pe);
	CHECK(kbd_decode(&ps, 0x02, &pe) && pe.ch == '!');
	(void)kbd_decode(&ps, 0x2A | 0x80, &pe);
	(void)kbd_decode(&ps, 0x38, &pe);
	CHECK(kbd_decode(&ps, 0x0F, &pe) && pe.alt);
	(void)kbd_decode(&ps, 0x38 | 0x80, &pe);
	CHECK(kbd_decode(&ps, 0x0F, &pe) && !pe.alt);

	TEST_DONE();
}
