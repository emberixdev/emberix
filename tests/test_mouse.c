/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The PS/2 mouse decoder and its pump, against a fake controller: packets move the cursor by
 * the nine-bit signed deltas, the screen edge clamps it, buttons are read from the flags, a lost
 * byte costs one packet, an overflow packet keeps its buttons and drops its motion, and the pump
 * never reads a keyboard byte as mouse data (or the other way round).
 */
#include <stdio.h>
#include "../kernel/gui/mouse.h"
#include "harness.h"

/* A controller that hands out a script of bytes, each tagged with where it came from. */
struct fake {
	uint8_t bytes[64];
	bool aux[64];
	unsigned n, at;
	unsigned limit;         /* how many bytes the status port will ever report */
};

static uint8_t f_status(void *ctx)
{
	struct fake *f = ctx;
	if (f->at >= f->n || f->at >= f->limit)
		return 0;
	return KBD_STATUS_DATA | (f->aux[f->at] ? KBD_STATUS_AUX : 0);
}

static uint8_t f_read(void *ctx)
{
	struct fake *f = ctx;
	if (f->at >= f->n)
		return 0;
	return f->bytes[f->at++];
}

static void put(struct fake *f, uint8_t b, bool aux)
{
	if (f->n < sizeof(f->bytes)) {
		f->bytes[f->n] = b;
		f->aux[f->n] = aux;
		f->n++;
	}
}

static void packet(struct fake *f, uint8_t flags, uint8_t dx, uint8_t dy)
{
	put(f, flags, true);
	put(f, dx, true);
	put(f, dy, true);
}

int main(void)
{
	struct mouse_state m;
	mouse_init(&m, 800, 600);
	CHECK(m.x == 400 && m.y == 300);
	/* speed 3 leaves a small move exactly as the mouse reported it, so the arithmetic below is
	 * about the decoder and not about the pointer's scaling (which is tested on its own) */
	mouse_set_speed(&m, 3);
	CHECK(!mouse_buttons(&m));

	/* one packet: +5 to the right, and +5 up on the mouse is -5 on the screen */
	CHECK(!mouse_packet(&m, 0x08));
	CHECK(!mouse_packet(&m, 5));
	CHECK(mouse_packet(&m, 5));
	CHECK(m.packets == 1);
	CHECK(m.x == 405 && m.y == 295);

	/* the sign lives in the flags, not in the byte: 0x10 in the flags means -256 */
	CHECK(!mouse_packet(&m, 0x18));
	CHECK(!mouse_packet(&m, 0x00));
	CHECK(mouse_packet(&m, 0x00));
	CHECK(m.x == 405 - 384 && m.y == 295);

	/* a packet that would leave the screen stops at its edge */
	for (int i = 0; i < 40; i++) {
		(void)mouse_packet(&m, 0x08);
		(void)mouse_packet(&m, 100);
		(void)mouse_packet(&m, 100);
	}
	CHECK(m.x == 799 && m.y == 0);

	/* buttons come from the low three bits of the flags */
	(void)mouse_packet(&m, 0x08 | 0x01);
	(void)mouse_packet(&m, 0);
	(void)mouse_packet(&m, 0);
	CHECK(m.left && !m.right && !m.middle);
	CHECK(mouse_buttons(&m));
	(void)mouse_packet(&m, 0x08 | 0x02);
	(void)mouse_packet(&m, 0);
	(void)mouse_packet(&m, 0);
	CHECK(!m.left && m.right);

	/* an overflow packet keeps its buttons and drops its motion */
	int x0 = m.x, y0 = m.y;
	uint32_t ov = m.overflows;
	(void)mouse_packet(&m, 0x08 | 0xC0 | 0x01);
	(void)mouse_packet(&m, 0x40);
	(void)mouse_packet(&m, 0x40);
	CHECK(m.overflows == ov + 1);
	CHECK(m.x == x0 && m.y == y0);
	CHECK(m.left);

	/* a first byte without bit 3 is not a packet start: it is dropped and counted */
	struct mouse_state r;
	mouse_init(&r, 320, 200);
	uint32_t rs = r.resyncs;
	CHECK(!mouse_packet(&r, 0x00));
	CHECK(!mouse_packet(&r, 0x01));
	CHECK(r.resyncs == rs + 2);
	CHECK(r.packets == 0);
	CHECK(r.x == 160 && r.y == 100);

	/* the pointer's speed: at 3 a small move is unchanged, at 9 it is three times as far, and a
	 * fast flick goes further still */
	struct mouse_state sp;
	mouse_init(&sp, 800, 600);
	mouse_set_speed(&sp, 3);
	(void)mouse_packet(&sp, 0x08);
	(void)mouse_packet(&sp, 2);
	(void)mouse_packet(&sp, 0);
	CHECK(sp.x == 402);
	mouse_set_speed(&sp, 9);
	int sx0 = sp.x;
	(void)mouse_packet(&sp, 0x08);
	(void)mouse_packet(&sp, 2);
	(void)mouse_packet(&sp, 0);
	CHECK(sp.x == sx0 + 6);
	int sx1 = sp.x;
	(void)mouse_packet(&sp, 0x08);
	(void)mouse_packet(&sp, 20);
	(void)mouse_packet(&sp, 0);
	CHECK(sp.x == sx1 + 90);
	mouse_set_speed(&sp, 0);
	CHECK(sp.speed == 1);
	mouse_set_speed(&sp, 99);
	CHECK(sp.speed == 10);

	/* a wheel mouse sends a fourth byte: signed motion, +1 a notch up */
	struct mouse_state w;
	mouse_init(&w, 640, 480);
	mouse_set_wheel(&w, true);
	CHECK(!mouse_packet(&w, 0x08));
	CHECK(!mouse_packet(&w, 0));
	CHECK(!mouse_packet(&w, 0));
	CHECK(mouse_packet(&w, 0x01));          /* one notch up */
	CHECK(w.wheel == 1);
	CHECK(w.packets == 1);
	CHECK(!mouse_packet(&w, 0x08));
	CHECK(!mouse_packet(&w, 0));
	CHECK(!mouse_packet(&w, 0));
	CHECK(mouse_packet(&w, 0xFF));          /* one notch down */
	CHECK(w.wheel == -1);
	/* without the negotiation the same bytes are two packets and no wheel */
	struct mouse_state nw;
	mouse_init(&nw, 640, 480);
	for (int i = 0; i < 3; i++)
		(void)mouse_packet(&nw, 0x08);
	CHECK(nw.packets == 1 && nw.wheel == 0);

	/* the pump: mouse bytes decode, keyboard bytes in the same stream are left to the keyboard */
	struct fake f = { 0 };
	put(&f, 0x1E, false);                   /* 'a' from the keyboard */
	packet(&f, 0x08, 3, 0);
	put(&f, 0x1F, false);                   /* 's' */
	packet(&f, 0x08 | 0x01, 0, 2);
	f.limit = sizeof(f.bytes);
	struct mouse_state p;
	mouse_init(&p, 800, 600);
	mouse_set_speed(&p, 3);
	struct kbd_port port = { f_status, f_read, &f };
	unsigned got = mouse_pump(&p, &port, MOUSE_PUMP_BUDGET);
	CHECK(got == f.n);
	CHECK(p.packets == 2);
	CHECK(p.x == 403 && p.y == 298);
	CHECK(p.left);
	/* the keyboard bytes were read and thrown away by this pump, so nothing reached the decoder */
	CHECK(p.resyncs == 0);

	/* the keyboard's pump stops at the mouse's byte and leaves it where it is. Reading it and
	 * throwing it away is what lost injected motion: this pump runs first, and it took every
	 * byte in the port before the mouse's pump could see one. */
	struct fake g = { 0 };
	packet(&g, 0x08, 9, 9);
	put(&g, 0x1E, false);
	g.limit = sizeof(g.bytes);
	struct kbd_state st;
	kbd_state_init(&st);
	struct kbd_port kp = { f_status, f_read, &g };
	unsigned seen = kbd_pump(&st, &kp, KBD_PUMP_BUDGET, NULL, NULL);
	CHECK(seen == 0);                       /* not one byte taken: the first one is the mouse's */
	CHECK(g.n == 4);                        /* and nothing left the stream */
	CHECK(g.at == 0);
	/* the mouse's pump then finds the whole packet where the keyboard's pump left it */
	struct mouse_state gp;
	mouse_init(&gp, 640, 480);
	CHECK(mouse_pump(&gp, &kp, MOUSE_PUMP_BUDGET) == 4);
	CHECK(gp.packets == 1);

	/* a keyboard byte ahead of the mouse's is still decoded, and the pump stops after it */
	struct fake k = { 0 };
	put(&k, 0x1E, false);
	packet(&k, 0x08, 9, 9);
	k.limit = sizeof(k.bytes);
	struct kbd_state st2;
	kbd_state_init(&st2);
	struct kbd_port kp2 = { f_status, f_read, &k };
	CHECK(kbd_pump(&st2, &kp2, KBD_PUMP_BUDGET, NULL, NULL) == 1);
	CHECK(k.n - k.at == 3);                 /* the mouse's three bytes are untouched */

	/* a controller that never empties is read exactly `budget` times, not forever */
	struct fake h = { 0 };
	h.limit = sizeof(h.bytes);
	h.n = sizeof(h.bytes);
	for (unsigned i = 0; i < sizeof(h.bytes); i++)
		h.aux[i] = true;
	struct mouse_state q;
	mouse_init(&q, 100, 100);
	struct kbd_port hp = { f_status, f_read, &h };
	CHECK(mouse_pump(&q, &hp, 8) == 8);
	CHECK(mouse_pump(&q, &hp, 0) == 0);
	/* the cursor is still inside the screen after a stream of garbage */
	CHECK(q.x >= 0 && q.x < 100 && q.y >= 0 && q.y < 100);
	TEST_DONE();
}
