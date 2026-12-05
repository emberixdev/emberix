/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Ember API, headless and on a canvas: Lights Out and Pad, written in Cinder, run by the
 * real machine and checked against an independent C oracle and on the pixels they draw.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/gui/ember.h"
#include "harness.h"

extern const uint8_t builtin_cinderlights[], builtin_cinderpad[], builtin_cinderhello[];
extern const size_t builtin_cinderlights_size, builtin_cinderpad_size, builtin_cinderhello_size;

#define CW 260
#define CH 260
static uint32_t fb[CW * CH];
static struct surface surf;
static struct cinder machine;

static uint32_t px(int x, int y)
{
	return fb[y * CW + x] & 0xFFFFFFu;
}

/* the oracle: the same scramble the program does, in C */
static void oracle_press(int lamp[25], int x, int y)
{
	static const int dx[5] = { 0, -1, 1, 0, 0 }, dy[5] = { 0, 0, 0, -1, 1 };
	for (int i = 0; i < 5; i++) {
		int nx = x + dx[i], ny = y + dy[i];
		if (nx >= 0 && nx < 5 && ny >= 0 && ny < 5)
			lamp[ny * 5 + nx] ^= 1;
	}
}

static void oracle_scramble(int lamp[25])
{
	int64_t seed = 20260101;
	memset(lamp, 0, 25 * sizeof(int));
	for (int i = 0; i < 10; i++) {
		seed = (seed * 1103515245 + 12345) % 2147483648LL;
		int c = (int)((seed / 65536) % 25);
		oracle_press(lamp, c % 5, c / 5);
	}
}

static bool run(struct ember_ctx *e, const uint8_t *b, size_t n, int key)
{
	memset(fb, 0, sizeof(fb));
	surf_init(&surf, fb, CW, CH, CW);
	e->s = &surf;
	e->x = 0;
	e->y = 0;
	e->w = CW;
	e->h = CH;
	e->key = key;
	e->clickx = e->clicky = -1;
	bool ok = ember_run(&machine, e, b, n);
	e->key = 0;
	return ok;
}

int main(void)
{
	struct ember_ctx e;
	ember_init(&e);

	/* headless: calls are counted, nothing drawn, and the program still runs */
	e.s = NULL;
	CHECK(ember_run(&machine, &e, builtin_cinderlights, builtin_cinderlights_size));
	CHECK(e.draw_calls >= 25);
	CHECK(e.slot[0] == 1);
	/* a text program draws nothing */
	struct ember_ctx t;
	ember_init(&t);
	CHECK(ember_run(&machine, &t, builtin_cinderhello, builtin_cinderhello_size));
	CHECK(t.draw_calls == 0);

	/* Lights Out against the oracle, slot for slot */
	ember_init(&e);
	CHECK(run(&e, builtin_cinderlights, builtin_cinderlights_size, 0));
	int lamp[25];
	oracle_scramble(lamp);
	int lit = 0;
	for (int i = 0; i < 25; i++) {
		CHECK(e.slot[5 + i] == lamp[i]);
		lit += lamp[i];
	}
	CHECK(lit > 0);
	for (int y = 0; y < 5; y++)
		for (int x = 0; x < 5; x++)
			CHECK(px(20 + x * 40 + 20, 28 + y * 40 + 20) ==
			      (lamp[y * 5 + x] ? gui_rgb(255, 196, 64) : gui_rgb(48, 52, 66)));
	CHECK(px(0, 0) == gui_rgb(24, 26, 34));                 /* clear() */
	CHECK(px(20 + 2 * 40, 28 + 2 * 40) == gui_rgb(90, 170, 255));   /* the cursor ring */

	/* a space press flips the plus shape */
	CHECK(run(&e, builtin_cinderlights, builtin_cinderlights_size, 32));
	oracle_press(lamp, 2, 2);
	for (int i = 0; i < 25; i++)
		CHECK(e.slot[5 + i] == lamp[i]);
	CHECK(e.slot[1] == 1);
	/* arrows move the cursor and cost no move; walls stop it */
	for (int i = 0; i < 6; i++)
		CHECK(run(&e, builtin_cinderlights, builtin_cinderlights_size, EK_RIGHT));
	CHECK(e.slot[2] == 4);
	CHECK(e.slot[1] == 1);
	/* a click */
	e.clickx = 20 + 5;
	memset(fb, 0, sizeof(fb));
	e.clicky = 28 + 5;
	e.key = 0;
	CHECK(ember_run(&machine, &e, builtin_cinderlights, builtin_cinderlights_size));
	CHECK(e.slot[2] == 0 && e.slot[3] == 0 && e.slot[1] == 2);
	oracle_press(lamp, 0, 0);
	for (int i = 0; i < 25; i++)
		CHECK(e.slot[5 + i] == lamp[i]);
	e.clickx = e.clicky = -1;

	/* solved: one plus-shaped pattern left, cursor on its centre, press it */
	for (int i = 0; i < 25; i++)
		e.slot[5 + i] = 0;
	{
		int p[25] = { 0 };
		oracle_press(p, 1, 1);
		for (int i = 0; i < 25; i++)
			e.slot[5 + i] = p[i];
	}
	e.slot[2] = 1;
	e.slot[3] = 1;
	e.slot[1] = 6;
	CHECK(run(&e, builtin_cinderlights, builtin_cinderlights_size, 32));
	for (int i = 0; i < 25; i++)
		CHECK(e.slot[5 + i] == 0);
	CHECK(e.slot[1] == 7);
	unsigned green = 0;
	for (int i = 0; i < CW * CH; i++)
		if ((fb[i] & 0xFFFFFFu) != gui_rgb(24, 26, 34) && (fb[i] & 0xFFFFFFu) != gui_rgb(48, 52, 66)) {
			uint32_t c = fb[i] & 0xFFFFFFu;
			if (((c >> 8) & 0xFF) > ((c >> 16) & 0xFF) + 30)
				green++;
		}
	CHECK(green > 20);                                /* "Solved in 7 moves" in green */
	/* once solved, a further press does nothing */
	CHECK(run(&e, builtin_cinderlights, builtin_cinderlights_size, 32));
	CHECK(e.slot[1] == 7);
	/* R scrambles again */
	CHECK(run(&e, builtin_cinderlights, builtin_cinderlights_size, 114));
	oracle_scramble(lamp);
	for (int i = 0; i < 25; i++)
		CHECK(e.slot[5 + i] == lamp[i]);

	/* Pad: a trail of coloured cells */
	struct ember_ctx p;
	ember_init(&p);
	CHECK(run(&p, builtin_cinderpad, builtin_cinderpad_size, 0));
	CHECK(p.slot[1] == 6 && p.slot[2] == 4);
	CHECK(run(&p, builtin_cinderpad, builtin_cinderpad_size, EK_RIGHT));
	CHECK(run(&p, builtin_cinderpad, builtin_cinderpad_size, EK_DOWN));
	CHECK(run(&p, builtin_cinderpad, builtin_cinderpad_size, '3'));
	CHECK(run(&p, builtin_cinderpad, builtin_cinderpad_size, EK_LEFT));
	CHECK(p.slot[1] == 6 && p.slot[2] == 5 && p.slot[5] == 3);
	CHECK(p.slot[10 + 4 * 12 + 7] == 1);              /* the first step, in colour 1 */
	CHECK(p.slot[10 + 5 * 12 + 7] == 1);
	CHECK(p.slot[10 + 5 * 12 + 6] == 3);              /* the last, after switching to colour 3 */
	CHECK(px(12 + 6 * 24 + 5, 28 + 5 * 24 + 5) == gui_rgb(100, 170, 255));
	CHECK(px(12 + 7 * 24 + 5, 28 + 4 * 24 + 5) == gui_rgb(255, 120, 80));
	/* space lifts the pen: the next step leaves no trail */
	CHECK(run(&p, builtin_cinderpad, builtin_cinderpad_size, 32));
	CHECK(run(&p, builtin_cinderpad, builtin_cinderpad_size, EK_LEFT));
	CHECK(p.slot[10 + 5 * 12 + 5] == 0);

	/* errors stop the program, not the machine: a bad type, a bad slot */
	CHECK(!ember_run(&machine, &p, (const uint8_t *)"junk", 4));
	CHECK(run(&p, builtin_cinderpad, builtin_cinderpad_size, 0));    /* and it recovers */
	TEST_DONE();
}
