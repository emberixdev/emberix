/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "kbd.h"

void kbd_state_init(struct kbd_state *st)
{
	if (!st)
		return;
	st->shift = st->ctrl = st->alt = st->super = st->caps = st->extended = st->release = false;
	st->shift_down = st->ctrl_down = st->alt_down = 0;
	st->super_down = false;
}

const char *kbd_special_name(enum kbd_special k)
{
	switch (k) {
	case KBD_NONE: return "none";
	case KBD_ENTER: return "Enter";
	case KBD_BACKSPACE: return "Backspace";
	case KBD_TAB: return "Tab";
	case KBD_ESC: return "Esc";
	case KBD_SPACE: return "Space";
	case KBD_UP: return "Up";
	case KBD_DOWN: return "Down";
	case KBD_LEFT: return "Left";
	case KBD_RIGHT: return "Right";
	case KBD_HOME: return "Home";
	case KBD_END: return "End";
	case KBD_DELETE: return "Delete";
	case KBD_PAGEUP: return "PageUp";
	case KBD_SUPER: return "Super";
	case KBD_PAGEDOWN: return "PageDown";
	case KBD_F1: return "F1";
	case KBD_F2: return "F2";
	case KBD_F3: return "F3";
	case KBD_F4: return "F4";
	case KBD_F5: return "F5";
	case KBD_F6: return "F6";
	case KBD_F7: return "F7";
	case KBD_F8: return "F8";
	case KBD_F9: return "F9";
	case KBD_F10: return "F10";
	case KBD_F11: return "F11";
	case KBD_F12: return "F12";
	}
	return "?";
}

/* Scancode set 1, the US layout: unshifted, then shifted. */
static const char plain[128] = {
	[0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
	[0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9', [0x0B] = '0',
	[0x0C] = '-', [0x0D] = '=', [0x10] = 'q', [0x11] = 'w', [0x12] = 'e',
	[0x13] = 'r', [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
	[0x18] = 'o', [0x19] = 'p', [0x1A] = '[', [0x1B] = ']',
	[0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
	[0x23] = 'h', [0x24] = 'j', [0x25] = 'k', [0x26] = 'l', [0x27] = ';',
	[0x28] = '\'', [0x29] = '`', [0x2B] = '\\',
	[0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b',
	[0x31] = 'n', [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '/',
	[0x39] = ' ', [0x4A] = '-', [0x4E] = '+',
};

static const char shifted[128] = {
	[0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$', [0x06] = '%',
	[0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0A] = '(', [0x0B] = ')',
	[0x0C] = '_', [0x0D] = '+', [0x1A] = '{', [0x1B] = '}', [0x27] = ':',
	[0x28] = '"', [0x29] = '~', [0x2B] = '|', [0x33] = '<', [0x34] = '>',
	[0x35] = '?',
};

/* The keypad digits, which only exist with Num Lock on; this build leaves them as digits. */
static const char keypad[128] = {
	[0x47] = '7', [0x48] = '8', [0x49] = '9', [0x4B] = '4', [0x4C] = '5',
	[0x4D] = '6', [0x4F] = '1', [0x50] = '2', [0x51] = '3', [0x52] = '0',
	[0x53] = '.',
};

static enum kbd_special special_of(uint8_t sc)
{
	switch (sc) {
	case 0x01: return KBD_ESC;
	case 0x0E: return KBD_BACKSPACE;
	case 0x0F: return KBD_TAB;
	case 0x1C: return KBD_ENTER;
	case 0x39: return KBD_SPACE;
	case 0x3B: return KBD_F1;
	case 0x3C: return KBD_F2;
	case 0x3D: return KBD_F3;
	case 0x3E: return KBD_F4;
	case 0x3F: return KBD_F5;
	case 0x40: return KBD_F6;
	case 0x41: return KBD_F7;
	case 0x42: return KBD_F8;
	case 0x43: return KBD_F9;
	case 0x44: return KBD_F10;
	case 0x57: return KBD_F11;
	case 0x58: return KBD_F12;
	}
	return KBD_NONE;
}

static enum kbd_special special_extended(uint8_t sc)
{
	switch (sc) {
	case 0x1C: return KBD_ENTER;
	case 0x35: return KBD_DELETE;
	case 0x47: return KBD_HOME;
	case 0x48: return KBD_UP;
	case 0x4B: return KBD_LEFT;
	case 0x4D: return KBD_RIGHT;
	case 0x4F: return KBD_END;
	case 0x50: return KBD_DOWN;
	case 0x53: return KBD_DELETE;
	case 0x49: return KBD_PAGEUP;
	case 0x5B: return KBD_SUPER;         /* the left Windows key */
	case 0x5C: return KBD_SUPER;         /* the right one */
	case 0x51: return KBD_PAGEDOWN;
	}
	return KBD_NONE;
}

/*
 * Each modifier has two keys, and the right-hand ones arrive behind the 0xE0 prefix, so the state
 * keeps which of them are down: releasing the right Shift must not clear a left Shift still held,
 * and the right-hand releases have to be seen at all (a release behind 0xE0 used to be dropped,
 * which left Ctrl or Shift stuck down for the rest of the session).
 */
#define MOD_LEFT  0x01
#define MOD_RIGHT 0x02

static void mod_set(struct kbd_state *st, uint8_t *mask, uint8_t bit, bool down)
{
	if (down)
		*mask |= bit;
	else
		*mask = (uint8_t)(*mask & ~bit);
	st->shift = st->shift_down != 0;
	st->ctrl = st->ctrl_down != 0;
	st->alt = st->alt_down != 0;
}

bool kbd_decode(struct kbd_state *st, uint8_t sc, struct kbd_event *out)
{
	if (!st || !out)
		return false;
	out->special = KBD_NONE;
	out->ch = '\0';
	out->ctrl = st->ctrl;
	out->shift = st->shift;
	out->alt = st->alt;
	out->super = st->super;

	if (sc == 0xE0) {
		st->extended = true;
		return false;
	}
	if (sc == 0xE1) {          /* the Pause key's prefix: swallowed */
		st->extended = false;
		return false;
	}
	bool extended = st->extended;
	st->extended = false;

	if (sc & 0x80) {           /* a release: only the modifiers matter */
		uint8_t code = (uint8_t)(sc & 0x7F);
		if (code == 0x2A)
			mod_set(st, &st->shift_down, MOD_LEFT, false);
		else if (code == 0x36)
			mod_set(st, &st->shift_down, MOD_RIGHT, false);
		else if (code == 0x1D)
			mod_set(st, &st->ctrl_down, extended ? MOD_RIGHT : MOD_LEFT, false);
		else if (code == 0x38)
			mod_set(st, &st->alt_down, extended ? MOD_RIGHT : MOD_LEFT, false);
		else if (extended && (code == 0x5B || code == 0x5C)) {
			st->super_down = false;
			st->super = false;
		}
		out->ctrl = st->ctrl;
		out->shift = st->shift;
		return false;
	}

	/* the modifiers, which produce no event of their own */
	if (sc == 0x2A || sc == 0x36) {
		mod_set(st, &st->shift_down, sc == 0x2A ? MOD_LEFT : MOD_RIGHT, true);
		return false;
	}
	if (sc == 0x1D) {
		mod_set(st, &st->ctrl_down, extended ? MOD_RIGHT : MOD_LEFT, true);
		return false;
	}
	if (!extended) {
		if (sc == 0x3A) {
			st->caps = !st->caps;
			return false;
		}
		if (sc == 0x45 || sc == 0x46)        /* Num Lock, Scroll Lock */
			return false;
	}
	if (extended && (sc == 0x5B || sc == 0x5C)) {
		st->super_down = true;
		st->super = true;
		/* the Windows key is an event of its own: it opens the Start menu */
		out->special = KBD_SUPER;
		out->super = true;
		return true;
	}
	if (sc == 0x38) {                        /* Alt: left, or right behind 0xE0 */
		mod_set(st, &st->alt_down, extended ? MOD_RIGHT : MOD_LEFT, true);
		return false;
	}

	out->ctrl = st->ctrl;
	out->shift = st->shift;
	enum kbd_special sp = extended ? special_extended(sc) : special_of(sc);
	if (sp != KBD_NONE) {
		out->special = sp;
		if (sp == KBD_SPACE)
			out->ch = ' ';
		out->alt = st->alt;
		out->super = st->super;
		return true;
	}
	if (extended)
		return false;                        /* arrows and friends are all handled above */

	char c = '\0';
	if (sc < 128 && keypad[sc])
		c = keypad[sc];
	else if (sc < 128 && plain[sc])
		c = plain[sc];
	if (!c)
		return false;
	if (c >= 'a' && c <= 'z') {
		if (st->shift != st->caps)
			c = (char)(c - 'a' + 'A');
	} else if (st->shift && sc < 128 && shifted[sc]) {
		c = shifted[sc];
	}
	out->ch = c;
	return true;
}

unsigned kbd_pump(struct kbd_state *st, const struct kbd_port *port, unsigned budget,
                  bool (*on_event)(const struct kbd_event *ev, void *ctx), void *ctx)
{
	if (!st || !port || !port->status || !port->read || budget == 0)
		return 0;
	unsigned n = 0;
	while (n < budget) {
		uint8_t status = port->status(port->ctx);
		if (!(status & KBD_STATUS_DATA))
			break;
		/* The port is shared with the mouse: an aux byte is the mouse's, and it is left in
		 * the port for the mouse's own pump. Reading it here and dropping it is how injected
		 * motion was being eaten - this pump runs first in the logon loop, took every byte,
		 * and threw the mouse's away. A timeout byte is a controller error and is consumed. */
		if (status & KBD_STATUS_AUX)
			break;
		uint8_t byte = port->read(port->ctx);
		n++;
		if (status & KBD_STATUS_TIMEOUT)
			continue;
		struct kbd_event ev;
		if (!kbd_decode(st, byte, &ev))
			continue;
		if (on_event && !on_event(&ev, ctx))
			break;
	}
	return n;
}
