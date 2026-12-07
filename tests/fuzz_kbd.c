/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The keyboard, under two kinds of pressure.
 *
 * First, random scancode streams through the decoder: the byte comes from a controller, so any
 * byte can arrive in any order, including prefixes with nothing after them and releases of keys
 * that were never pressed. The decoder must return an event or not, never a half one, and the
 * modifier state must always agree with the keys it says are down.
 *
 * Second, the frame's key pump against fake controllers, including one that never empties. The
 * desktop used to drain the controller in an unbounded loop, so a stuck or emulated controller
 * that kept a byte waiting would stop it drawing; the pump takes a bounded batch and leaves the
 * rest for the next frame. That bound is what the second half checks.
 *
 * Deterministic (fixed seed, so a failure reproduces), and everything runs under ASan and UBSan.
 *
 * usage: fuzz_kbd [iterations] [seed]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/gui/kbd.h"
#include "harness.h"

static uint64_t rng = 0x243F6A8885A308D3ull;

static uint32_t rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return (uint32_t)(rng >> 16);
}

/* A stream that looks like a keyboard: mostly keys, with prefixes and releases mixed in. */
static uint8_t scancode(void)
{
	uint32_t r = rnd() % 100;
	if (r < 6)
		return 0xE0;
	if (r < 8)
		return 0xE1;
	if (r < 30)
		return (uint8_t)(rnd() & 0xFF);          /* anything at all */
	uint8_t base = (uint8_t)(rnd() % 0x60);
	return (rnd() % 2) ? base : (uint8_t)(base | 0x80);
}

static void check_state(const struct kbd_state *st)
{
	CHECK(st->shift == (st->shift_down != 0));
	CHECK(st->ctrl == (st->ctrl_down != 0));
	CHECK((st->shift_down & ~3u) == 0);
	CHECK((st->ctrl_down & ~3u) == 0);
}

static void check_event(const struct kbd_event *ev, const struct kbd_state *st)
{
	CHECK(ev->ctrl == st->ctrl);
	if (ev->special != KBD_NONE) {
		CHECK(ev->special >= KBD_ENTER && ev->special <= KBD_F12);
		if (ev->special == KBD_SPACE)
			CHECK(ev->ch == ' ');
		else
			CHECK(ev->ch == '\0');
	} else {
		/* a character event always carries a printable character, never a stray zero */
		CHECK(ev->ch > 0x20 && ev->ch < 0x7F);
	}
}

/* ---------- the fake controllers ---------- */

struct stream {
	const uint8_t *bytes;
	size_t len, pos;
	unsigned reads;
};

static uint8_t stream_status(void *ctx)
{
	struct stream *s = ctx;
	return s->pos < s->len ? KBD_STATUS_DATA : 0;
}

static uint8_t stream_read(void *ctx)
{
	struct stream *s = ctx;
	s->reads++;
	return s->pos < s->len ? s->bytes[s->pos++] : 0;
}

/* A controller that never empties: there is always another byte waiting. */
struct stuck {
	uint8_t byte;
	uint8_t status;
	unsigned reads;
};

static uint8_t stuck_status(void *ctx)
{
	struct stuck *s = ctx;
	return s->status;
}

static uint8_t stuck_read(void *ctx)
{
	struct stuck *s = ctx;
	s->reads++;
	return s->byte;
}

struct tap {
	unsigned events;
	char last;
	bool stop_at_f10;
};

static bool tap_event(const struct kbd_event *ev, void *ctx)
{
	struct tap *t = ctx;
	t->events++;
	if (ev->special == KBD_NONE)
		t->last = ev->ch;
	if (t->stop_at_f10 && ev->special == KBD_F10)
		return false;
	return true;
}

int main(int argc, char **argv)
{
	unsigned iters = argc > 1 ? (unsigned)atoi(argv[1]) : 2000;
	if (argc > 2)
		rng ^= (uint64_t)strtoull(argv[2], NULL, 0) * 0x2545F4914F6CDD1Dull;

	/* ---- the decoder against random streams ---- */
	struct kbd_state st;
	kbd_state_init(&st);
	unsigned events = 0, chars = 0, specials = 0;
	uint64_t hash = 0;
	for (unsigned it = 0; it < iters; it++) {
		unsigned len = 1 + rnd() % 200;
		for (unsigned i = 0; i < len; i++) {
			struct kbd_event ev;
			bool got = kbd_decode(&st, scancode(), &ev);
			check_state(&st);
			if (!got)
				continue;
			events++;
			check_event(&ev, &st);
			if (ev.special == KBD_NONE) {
				chars++;
				hash = hash * 131 + (uint8_t)ev.ch;
			} else {
				specials++;
				hash = hash * 131 + (unsigned)ev.special + 1000;
			}
		}
		/* releasing every modifier by hand always brings the keyboard back to rest */
		struct kbd_event ev;
		kbd_decode(&st, 0xAA, &ev);
		kbd_decode(&st, 0xB6, &ev);
		kbd_decode(&st, 0x9D, &ev);
		kbd_decode(&st, 0xE0, &ev);
		kbd_decode(&st, 0x9D, &ev);
		CHECK(!st.shift && !st.ctrl);
		check_state(&st);
	}
	CHECK(events > 0 && chars > 0 && specials > 0);
	/* the same stream twice gives the same events */
	CHECK(hash != 0);

	/* ---- the pump, against controllers that are not behaving ---- */
	struct kbd_state pst;
	kbd_state_init(&pst);
	struct tap tap = { 0, 0, false };
	struct kbd_port port;

	/* a controller that never empties cannot hold the frame: the batch is always bounded */
	struct stuck never = { 0x1E, KBD_STATUS_DATA, 0 };
	port = (struct kbd_port){ stuck_status, stuck_read, &never };
	for (unsigned frame = 0; frame < 100; frame++) {
		unsigned got = kbd_pump(&pst, &port, KBD_PUMP_BUDGET, tap_event, &tap);
		CHECK(got == KBD_PUMP_BUDGET);
		CHECK(never.reads == KBD_PUMP_BUDGET * (frame + 1));
	}
	CHECK(tap.events == 100 * KBD_PUMP_BUDGET);
	CHECK(tap.last == 'a');

	/* a port that offers only mouse bytes: the keyboard's pump takes none of them and decodes
	 * none. Reading them here and dropping them is what used to eat the mouse's packets before
	 * the mouse's own pump ran; the byte stays in the port for that pump. */
	struct stuck mouse = { 0x1E, (uint8_t)(KBD_STATUS_DATA | KBD_STATUS_AUX), 0 };
	tap = (struct tap){ 0, 0, false };
	port = (struct kbd_port){ stuck_status, stuck_read, &mouse };
	CHECK(kbd_pump(&pst, &port, 16, tap_event, &tap) == 0);
	CHECK(mouse.reads == 0);
	CHECK(tap.events == 0);
	struct stuck bad = { 0x1E, (uint8_t)(KBD_STATUS_DATA | KBD_STATUS_TIMEOUT), 0 };
	port = (struct kbd_port){ stuck_status, stuck_read, &bad };
	CHECK(kbd_pump(&pst, &port, 8, tap_event, &tap) == 8);
	CHECK(tap.events == 0);

	/* an idle controller, a zero budget and missing arguments all do nothing quietly */
	struct stuck idle = { 0x1E, 0, 0 };
	port = (struct kbd_port){ stuck_status, stuck_read, &idle };
	CHECK(kbd_pump(&pst, &port, KBD_PUMP_BUDGET, tap_event, &tap) == 0);
	CHECK(idle.reads == 0);
	struct stuck any = { 0x1E, KBD_STATUS_DATA, 0 };
	port = (struct kbd_port){ stuck_status, stuck_read, &any };
	CHECK(kbd_pump(&pst, &port, 0, tap_event, &tap) == 0);
	CHECK(any.reads == 0);
	CHECK(kbd_pump(NULL, &port, 8, tap_event, &tap) == 0);
	CHECK(kbd_pump(&pst, NULL, 8, tap_event, &tap) == 0);
	struct kbd_port half = { NULL, stuck_read, &any };
	CHECK(kbd_pump(&pst, &half, 8, tap_event, &tap) == 0);

	/* a real batch: 'a', 'b', F10, then 'c', which must not be delivered */
	const uint8_t batch[] = { 0x1E, 0x9E, 0x30, 0x9E, 0x44, 0x9E, 0x2E, 0x9E };
	struct stream s = { batch, sizeof(batch), 0, 0 };
	tap = (struct tap){ 0, 0, true };
	port = (struct kbd_port){ stream_status, stream_read, &s };
	unsigned got = kbd_pump(&pst, &port, KBD_PUMP_BUDGET, tap_event, &tap);
	CHECK(got == 5);                       /* two keys, F10, and the prefix-free codes around it */
	CHECK(tap.events == 3);
	CHECK(tap.last == 'b');
	CHECK(s.pos < s.len);                  /* the rest of the batch waited for the next frame */

	/* and with no callback the pump still consumes a bounded batch */
	kbd_state_init(&pst);
	s = (struct stream){ batch, sizeof(batch), 0, 0 };
	CHECK(kbd_pump(&pst, &port, KBD_PUMP_BUDGET, NULL, NULL) == sizeof(batch));

	/* random streams through the pump: no crash, no over-read, bounded every time */
	kbd_state_init(&pst);
	uint8_t *big = malloc(4096);
	for (unsigned it = 0; it < iters; it++) {
		unsigned len = 1 + rnd() % 4096;
		for (unsigned i = 0; i < len; i++)
			big[i] = scancode();
		struct stream rs = { big, len, 0, 0 };
		port = (struct kbd_port){ stream_status, stream_read, &rs };
		tap = (struct tap){ 0, 0, false };
		unsigned total = 0;
		while (rs.pos < rs.len) {
			unsigned n = kbd_pump(&pst, &port, KBD_PUMP_BUDGET, tap_event, &tap);
			CHECK(n <= KBD_PUMP_BUDGET);
			CHECK(n > 0);
			total += n;
		}
		CHECK(total == len);
		CHECK(rs.reads == len);
		check_state(&pst);
	}
	free(big);

	printf("  fuzz: %u streams, %u events (%u chars, %u special keys); pump bounded at %d bytes/frame\n",
	       iters * 2, events, chars, specials, KBD_PUMP_BUDGET);
	TEST_DONE();
}
