/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The PS/2 mouse, as far as the desktop needs it: three-byte packets in, a cursor position and
 * a button state out.
 *
 * Like the keyboard, the decoder is a pure function of one byte and a small state, and the
 * controller is reached through the same two calls (status port, data port). That is what lets
 * the whole thing be checked on the host against a fake controller, and fuzzed with random byte
 * streams, instead of by waving a mouse at a running machine.
 *
 * The controller is shared with the keyboard: a byte's status bit 5 says it came from the mouse.
 * The keyboard's pump drops mouse bytes and this pump drops keyboard bytes, so neither decoder
 * ever sees the other's data - that split is the whole point, because mouse bytes decoded as
 * scancodes used to look like key presses.
 */
#ifndef GUI_MOUSE_H
#define GUI_MOUSE_H

#include <emberix/types.h>
#include "kbd.h"

/* How many bytes one frame will take. A controller that never empties must not stall drawing. */
#define MOUSE_PUMP_BUDGET 64

struct mouse_state {
	int x, y;               /* the cursor, in pixels */
	int w, h;               /* the screen it is kept inside */
	bool left, right, middle;
	bool moved;             /* a packet moved it since the caller last looked */
	bool wheel_mode;        /* the mouse reports a fourth byte: the wheel's motion */
	unsigned speed;         /* 1..10, the pointer's sensitivity; 5 is the default */
	int8_t wheel;           /* the wheel's motion in the last packet, +1 = up a notch */
	uint8_t buf[4];         /* the packet being assembled */
	uint8_t have;           /* how many of its bytes are in */
	uint32_t packets;       /* complete packets */
	uint32_t resyncs;       /* bytes thrown away because a packet's first byte was missing */
	uint32_t overflows;     /* packets whose motion counters had overflowed */
	int acc_x, acc_y;       /* sixths of a pixel carried between packets, so a low speed
				 * setting slows the pointer instead of freezing it */
};

void mouse_init(struct mouse_state *m, int w, int h);
/* A mouse that answered the IntelliMouse negotiation sends a fourth byte per packet: the
 * wheel's motion, signed, one notch per unit. */
void mouse_set_wheel(struct mouse_state *m, bool on);
/* 1..10. A packet's motion is scaled by it, and a fast flick is scaled further, which is what
 * makes the pointer cross the screen in one move without making small moves jump. */
void mouse_set_speed(struct mouse_state *m, unsigned speed);

/*
 * One byte from the controller's data port. True when the byte completed a packet. The first
 * byte of a packet has bit 3 set; a byte that does not is dropped and counted as a resync, so a
 * lost byte costs one packet instead of garbling every packet after it.
 */
bool mouse_packet(struct mouse_state *m, uint8_t byte);

/*
 * Move at most `budget` mouse bytes through the decoder, dropping keyboard bytes and timeout
 * bytes. Returns the bytes read, so the caller knows whether anything happened.
 */
unsigned mouse_pump(struct mouse_state *m, const struct kbd_port *port, unsigned budget);

/* True when either button is down: what the caller compares between frames. */
bool mouse_buttons(const struct mouse_state *m);

#endif
