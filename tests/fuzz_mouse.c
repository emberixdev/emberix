/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Random bytes into the mouse decoder and its pump. What must hold whatever the controller
 * sends: the cursor never leaves the screen, a packet's assembly never runs past three bytes,
 * the pump reads at most its budget, and no byte stream makes the decoder lose count.
 *
 * Usage: fuzz_mouse [iterations] [seed]
 */
#include <stdio.h>
#include <stdlib.h>
#include "../kernel/gui/mouse.h"
#include "harness.h"

static uint32_t rng_state = 1;
static uint32_t rnd(void)
{
	rng_state = rng_state * 1664525u + 1013904223u;
	return rng_state >> 8;
}

struct stream {
	uint8_t byte;
	bool aux;
};

static struct stream buf[256];
static unsigned n, at;

static uint8_t s_status(void *ctx)
{
	(void)ctx;
	if (at >= n)
		return 0;
	return KBD_STATUS_DATA | (buf[at].aux ? KBD_STATUS_AUX : 0);
}

static uint8_t s_read(void *ctx)
{
	(void)ctx;
	return at < n ? buf[at++].byte : 0;
}

int main(int argc, char **argv)
{
	unsigned iters = argc > 1 ? (unsigned)atoi(argv[1]) : 20000;
	if (argc > 2)
		rng_state = (uint32_t)atoi(argv[2]);
	for (unsigned it = 0; it < iters; it++) {
		struct mouse_state m;
		mouse_init(&m, 640, 480);
		n = (unsigned)(rnd() % 200) + 1;     /* well inside the 256-byte buffer */
		at = 0;
		for (unsigned i = 0; i < n; i++) {
			buf[i].byte = (uint8_t)rnd();
			buf[i].aux = (rnd() & 1) != 0;
		}
		struct kbd_port port = { s_status, s_read, NULL };
		unsigned budget = (unsigned)(rnd() % (MOUSE_PUMP_BUDGET + 1));
		unsigned got = mouse_pump(&m, &port, budget);
		CHECK(got <= budget);
		CHECK(got <= n);
		CHECK(m.have < 3);
		CHECK(m.x >= 0 && m.x < 640);
		CHECK(m.y >= 0 && m.y < 480);
		/* every complete packet is three bytes, and no packet comes from fewer */
		CHECK(m.packets * 3 <= got + 3);
		CHECK(m.packets + m.resyncs <= got + 1);
	}
	TEST_DONE();
}
