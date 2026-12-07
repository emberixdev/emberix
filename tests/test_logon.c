/* SPDX-License-Identifier: Apache-2.0 */
/* The logon screen's click arithmetic, checked against synthetic mouse packets.
 *
 * The QEMU monitor in this build delivers no mouse motion (mouse_move is a no-op and
 * input-send-event does not exist), so the device path cannot prove that a click lands on a row.
 * What can be proved here is the part that would otherwise be a guess: given a pointer position
 * produced by the real decoder, which profile does a click choose? These packets are synthetic and
 * this test says so. */
#include "harness.h"
#include "../kernel/gui/logon.h"
#include "../kernel/gui/mouse.h"

static void feed(struct mouse_state *m, int dx, int dy, bool left)
{
	uint8_t b0 = (uint8_t)(0x08 | (left ? 0x01 : 0) | ((dy < 0) ? 0x20 : 0) | ((dx < 0) ? 0x10 : 0));
	CHECK(!mouse_packet(m, b0));
	CHECK(!mouse_packet(m, (uint8_t)(dx < 0 ? dx + 256 : dx)));
	CHECK(mouse_packet(m, (uint8_t)(dy < 0 ? dy + 256 : dy)));
}

int main(void)
{
	struct mouse_state m;
	mouse_init(&m, 1024, 768);
	CHECK(m.x == 512 && m.y == 384);
	/* The grid is 128x48 at 1024x768 with an 8x16 cell; the list starts on row 22. */
	CHECK(logon_row_at(384, 768, 48, 22, 2) == -1);   /* row 24: below the list */
	CHECK(logon_row_at(352, 768, 48, 22, 2) == 0);    /* row 22: the first profile */
	CHECK(logon_row_at(368, 768, 48, 22, 2) == 1);    /* row 23: the second */
	CHECK(logon_row_at(367, 768, 48, 22, 2) == 0);    /* the last pixel row of the first */
	CHECK(logon_row_at(0, 768, 48, 22, 2) == -1);
	CHECK(logon_row_at(767, 768, 48, 22, 2) == -1);
	CHECK(logon_row_at(-1, 768, 48, 22, 2) == -1);
	CHECK(logon_row_at(352, 0, 48, 22, 2) == -1);     /* no height, no answer */
	CHECK(logon_row_at(352, 768, 0, 22, 2) == -1);
	CHECK(logon_row_at(352, 768, 48, 22, 0) == -1);   /* no profiles, no answer */

	/* A real decoder, real packets: the mouse's Y grows up, so a positive dy moves the pointer
	 * up the screen. One notch from the middle lands on the second profile, the next on the
	 * first, and the one after that is above the list. */
	feed(&m, 0, 8, false);
	CHECK(m.y < 384);
	CHECK(logon_row_at(m.y, 768, 48, 22, 2) == 1);    /* row 23: Guest */
	feed(&m, 0, 8, false);
	CHECK(logon_row_at(m.y, 768, 48, 22, 2) == 0);    /* row 22: Owner */
	feed(&m, 0, 8, false);
	CHECK(logon_row_at(m.y, 768, 48, 22, 2) == -1);   /* row 21: above the list */
	/* The button state the click path requires: a hover is not a click. */
	feed(&m, 0, 0, true);
	CHECK(m.left);
	feed(&m, 0, 0, false);
	CHECK(!m.left);
	TEST_DONE();
}
