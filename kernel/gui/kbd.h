/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The keyboard, as far as the desktop needs it: PS/2 scancodes in, keys out.
 *
 * The decoder is a pure function of one byte and a small state, so the whole key map is
 * checked on the host against the scancode table instead of by typing at a running machine.
 * Reading the controller's port is the desktop's job (kernel/gui/desktop.c), which keeps this
 * file free of hardware so the test suite can link it.
 */
#ifndef GUI_KBD_H
#define GUI_KBD_H

#include <emberix/types.h>

enum kbd_special {
	KBD_NONE = 0,
	KBD_ENTER, KBD_BACKSPACE, KBD_TAB, KBD_ESC, KBD_SPACE,
	KBD_UP, KBD_DOWN, KBD_LEFT, KBD_RIGHT,
	KBD_HOME, KBD_END, KBD_DELETE, KBD_PAGEUP, KBD_PAGEDOWN, KBD_SUPER,
	KBD_F1, KBD_F2, KBD_F3, KBD_F4, KBD_F5, KBD_F6, KBD_F7, KBD_F8, KBD_F9, KBD_F10,
	KBD_F11, KBD_F12,
};

struct kbd_event {
	enum kbd_special special;   /* KBD_NONE for an ordinary character */
	char ch;                    /* the character, when special is KBD_NONE */
	bool ctrl;                  /* Ctrl was held (Ctrl+S in the editor) */
	bool shift;                 /* Shift was held (Shift+Up scrolls like PageUp) */
	bool alt;                   /* Alt was held (Alt+Tab switches windows) */
	bool super;                 /* the Windows key was held (it opens the Start menu) */
};

struct kbd_state {
	bool shift;                 /* Shift is held, either one */
	bool ctrl;                  /* Ctrl is held, either one */
	bool alt;                   /* Alt is held, either one */
	bool super;                 /* the Windows key is held */
	bool caps;
	bool extended;              /* the last byte was the 0xE0 prefix */
	bool release;               /* the last byte was a release */
	uint8_t shift_down;         /* which Shift keys are down: 1 left, 2 right */
	uint8_t ctrl_down;          /* which Ctrl keys are down: 1 left, 2 right */
	uint8_t alt_down;           /* which Alt keys are down: 1 left, 2 right */
	bool super_down;            /* the Windows key is held (it has only one) */
};

void kbd_state_init(struct kbd_state *st);
/*
 * One scancode (set 1, as the i8042 delivers it). Returns true when a key press produced an
 * event; modifier changes and key releases return false but still update the state.
 */
bool kbd_decode(struct kbd_state *st, uint8_t sc, struct kbd_event *out);

const char *kbd_special_name(enum kbd_special k);

/*
 * The controller as two calls, so the pump below can be checked on the host against a fake
 * one. status is the status port (bit 0 a byte is waiting, bit 5 it is mouse data, bit 6 the
 * controller timed out); read is the data port.
 */
struct kbd_port {
	uint8_t (*status)(void *ctx);
	uint8_t (*read)(void *ctx);
	void *ctx;
};

#define KBD_STATUS_DATA    0x01
#define KBD_STATUS_AUX     0x20
#define KBD_STATUS_TIMEOUT 0x40

/* How many bytes one frame will take. A controller that never empties must not stall drawing. */
#define KBD_PUMP_BUDGET 64

/*
 * Move at most `budget` bytes from the controller through the decoder, calling on_event for each
 * key press; on_event returns false to stop early. Mouse bytes and timeout bytes are read and
 * dropped, since the keyboard's port is shared with the mouse. Returns the bytes read, so the
 * caller knows whether anything happened.
 */
unsigned kbd_pump(struct kbd_state *st, const struct kbd_port *port, unsigned budget,
                  bool (*on_event)(const struct kbd_event *ev, void *ctx), void *ctx);

#endif
