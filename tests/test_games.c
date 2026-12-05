/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The three desktop games, driven on the host: the rules, the board generation, and the
 * drawing, which is checked by counting the pixels it changed.
 *
 * The same three games are written in Cinder in core/lua/games/ and exercised by
 * tests/lua/test_games.lua on a real Lua 5.4; this file is the C version the desktop runs
 * today, and the two are meant to agree rule for rule.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../kernel/gui/games.h"
#include "../kernel/gui/theme.h"
#include "harness.h"

#define W 420
#define H 420
static uint32_t fb[W * H];
static struct surface screen;
static struct game g;

static void reset(void)
{
	memset(fb, 0x33, sizeof(fb));
	surf_init(&screen, fb, W, H, W);
}

static int changed(void)
{
	int n = 0;
	for (size_t i = 0; i < sizeof(fb) / sizeof(fb[0]); i++)
		if (fb[i] != 0x33333333u)
			n++;
	return n;
}

/* Put the cursor on (x, y) with the keys the player has, then act. */
static void cursor_to(struct game *gm, int x, int y)
{
	while (gm->cx > x)
		game_key(gm, 'a');
	while (gm->cx < x)
		game_key(gm, 'd');
	while (gm->cy > y)
		game_key(gm, 'w');
	while (gm->cy < y)
		game_key(gm, 's');
}

static void lights_press_board(uint8_t on[LIGHTS_H][LIGHTS_W], int x, int y)
{
	static const int dx[5] = { 0, -1, 1, 0, 0 };
	static const int dy[5] = { 0, 0, 0, -1, 1 };
	for (int i = 0; i < 5; i++) {
		int nx = x + dx[i], ny = y + dy[i];
		if (nx >= 0 && nx < LIGHTS_W && ny >= 0 && ny < LIGHTS_H)
			on[ny][nx] = !on[ny][nx];
	}
}

/* Every Lights Out position this game can make is solvable by construction; this proves it
 * from the outside, the way a player would have to: try the 32 first-row press patterns and
 * chase the lights down, which solves any solvable 5x5 board. */
static bool lights_solvable(const struct game *src)
{
	for (unsigned mask = 0; mask < 32; mask++) {
		uint8_t on[LIGHTS_H][LIGHTS_W];
		memcpy(on, src->on, sizeof(on));
		for (int x = 0; x < LIGHTS_W; x++)
			if (mask & (1u << x))
				lights_press_board(on, x, 0);
		for (int y = 1; y < LIGHTS_H; y++)
			for (int x = 0; x < LIGHTS_W; x++)
				if (on[y - 1][x])
					lights_press_board(on, x, y);
		bool off = true;
		for (int y = 0; y < LIGHTS_H; y++)
			for (int x = 0; x < LIGHTS_W; x++)
				if (on[y][x])
					off = false;
		if (off)
			return true;
	}
	return false;
}

static int mine_count(const struct game *gm)
{
	int n = 0;
	for (int y = 0; y < MINE_H; y++)
		for (int x = 0; x < MINE_W; x++)
			n += gm->mine[y][x] ? 1 : 0;
	return n;
}

static int mines_near(const struct game *gm, int x, int y)
{
	int n = 0;
	for (int dy = -1; dy <= 1; dy++)
		for (int dx = -1; dx <= 1; dx++) {
			int nx = x + dx, ny = y + dy;
			if (nx >= 0 && nx < MINE_W && ny >= 0 && ny < MINE_H && gm->mine[ny][nx])
				n++;
		}
	return n;
}

static void test_mines(void)
{
	/* the first click is safe, for every seed: no mine on it or around it */
	for (uint32_t seed = 1; seed <= 40; seed++) {
		game_start(&g, GAME_MINES, seed);
		CHECK(!g.placed);
		CHECK(mine_count(&g) == 0);
		cursor_to(&g, 4, 4);
		game_key(&g, ' ');
		CHECK(g.placed);
		CHECK(!g.dead);
		CHECK(mine_count(&g) == MINE_MINES);
		CHECK(mines_near(&g, 4, 4) == 0);
		CHECK(g.open[4][4]);
		CHECK(g.opened >= 1);
	}

	/* clearing every cell that is not a mine wins, and the count is exact */
	game_start(&g, GAME_MINES, 7);
	cursor_to(&g, 0, 0);
	game_key(&g, ' ');                  /* places the mines, first click safe */
	for (int y = 0; y < MINE_H; y++)
		for (int x = 0; x < MINE_W; x++) {
			if (g.mine[y][x])
				continue;
			cursor_to(&g, x, y);
			game_key(&g, ' ');
			CHECK(!g.dead);
		}
	CHECK(g.won);
	CHECK(g.opened == MINE_W * MINE_H - MINE_MINES);
	char buf[96];
	CHECK(game_status(&g, buf, sizeof(buf)) != NULL && buf[0] != '\0');

	/* a flag counts, unflags, and a flagged cell cannot be opened */
	game_start(&g, GAME_MINES, 11);
	cursor_to(&g, 3, 3);
	game_key(&g, 'f');
	CHECK(g.flags == 1);
	CHECK(g.flag[3][3]);
	game_key(&g, ' ');
	CHECK(!g.open[3][3]);
	game_key(&g, 'f');
	CHECK(g.flags == 0);

	/* opening a mine loses, and the board shows where they all were */
	game_start(&g, GAME_MINES, 3);
	cursor_to(&g, 0, 0);
	game_key(&g, ' ');
	int mx = -1, my = -1;
	for (int y = 0; y < MINE_H && mx < 0; y++)
		for (int x = 0; x < MINE_W; x++)
			if (g.mine[y][x]) {
				mx = x;
				my = y;
				break;
			}
	CHECK(mx >= 0);
	cursor_to(&g, mx, my);
	game_key(&g, ' ');
	CHECK(g.dead);
	CHECK(game_over(&g));
	for (int y = 0; y < MINE_H; y++)
		for (int x = 0; x < MINE_W; x++)
			if (g.mine[y][x])
				CHECK(g.open[y][x]);
	/* and a dead board ignores the keys until it is restarted */
	unsigned before = g.opened;
	game_key(&g, ' ');
	CHECK(g.opened == before);
	game_key(&g, 'r');
	CHECK(!g.dead && !g.won && g.opened == 0 && !g.placed);
}

static void test_snake(void)
{
	game_start(&g, GAME_SNAKE, 5);
	CHECK(g.len == 3);
	CHECK(!game_over(&g));
	int hx = g.body_x[0], hy = g.body_y[0];
	game_key(&g, 'd');
	CHECK(g.body_x[0] == hx + 1 && g.body_y[0] == hy);
	CHECK(g.steps == 1);
	/* the tail follows: the second segment is where the head was */
	CHECK(g.body_x[1] == hx && g.body_y[1] == hy);

	/* turning straight back into your own neck is refused, not fatal */
	game_key(&g, 'a');
	CHECK(g.dir_x == 1);

	/* walking into the right wall ends it */
	game_start(&g, GAME_SNAKE, 5);
	for (int i = 0; i < SNAKE_W + 4 && !game_over(&g); i++)
		game_key(&g, 'd');
	CHECK(game_over(&g));
	char buf[96];
	CHECK(game_status(&g, buf, sizeof(buf)) != NULL && buf[0] != '\0');
	game_key(&g, 'r');
	CHECK(!game_over(&g) && g.len == 3 && g.score == 0);

	/* food is never on the snake */
	for (uint32_t seed = 1; seed <= 20; seed++) {
		game_start(&g, GAME_SNAKE, seed);
		bool on_body = false;
		for (unsigned i = 0; i < g.len; i++)
			if (g.body_x[i] == g.food_x && g.body_y[i] == g.food_y)
				on_body = true;
		CHECK(!on_body);
		CHECK(g.food_x >= 0 && g.food_x < SNAKE_W);
		CHECK(g.food_y >= 0 && g.food_y < SNAKE_H);
	}

	/* eating grows the snake and scores: steer it onto the food */
	game_start(&g, GAME_SNAKE, 9);
	unsigned len0 = g.len;
	for (int guard = 0; guard < 400 && g.score == 0 && !game_over(&g); guard++) {
		if (g.body_x[0] < g.food_x)
			game_key(&g, 'd');
		else if (g.body_x[0] > g.food_x)
			game_key(&g, 'a');
		else if (g.body_y[0] < g.food_y)
			game_key(&g, 's');
		else if (g.body_y[0] > g.food_y)
			game_key(&g, 'w');
	}
	CHECK(g.score == 10);
	CHECK(g.len == len0 + 1);
}

static void test_lights(void)
{
	for (uint32_t seed = 1; seed <= 12; seed++) {
		game_start(&g, GAME_LIGHTS, seed);
		CHECK(!game_solved(&g));        /* a puzzle that starts solved is not a puzzle */
		CHECK(lights_solvable(&g));
		CHECK(g.moves == 0);
	}
	/* a press flips the cell and its neighbours, and pressing again undoes it */
	game_start(&g, GAME_LIGHTS, 4);
	uint8_t before[LIGHTS_H][LIGHTS_W];
	memcpy(before, g.on, sizeof(before));
	cursor_to(&g, 2, 2);
	game_key(&g, ' ');
	CHECK(g.moves == 1);
	CHECK(g.on[2][2] != before[2][2]);
	CHECK(g.on[2][1] != before[2][1]);
	CHECK(g.on[1][2] != before[1][2]);
	CHECK(g.on[2][3] != before[2][3]);
	CHECK(g.on[3][2] != before[3][2]);
	CHECK(g.on[0][0] == before[0][0]);
	game_key(&g, ' ');
	CHECK(memcmp(before, g.on, sizeof(before)) == 0);
	CHECK(g.moves == 2);

	/* solving it: find a press set with the chase, then play it on the game itself */
	game_start(&g, GAME_LIGHTS, 6);
	uint8_t on[LIGHTS_H][LIGHTS_W];
	uint8_t press[LIGHTS_H][LIGHTS_W];
	bool found = false;
	for (unsigned mask = 0; mask < 32 && !found; mask++) {
		memcpy(on, g.on, sizeof(on));
		memset(press, 0, sizeof(press));
		for (int x = 0; x < LIGHTS_W; x++)
			if (mask & (1u << x)) {
				lights_press_board(on, x, 0);
				press[0][x] = 1;
			}
		for (int y = 1; y < LIGHTS_H; y++)
			for (int x = 0; x < LIGHTS_W; x++)
				if (on[y - 1][x]) {
					lights_press_board(on, x, y);
					press[y][x] = 1;
				}
		bool off = true;
		for (int y = 0; y < LIGHTS_H; y++)
			for (int x = 0; x < LIGHTS_W; x++)
				if (on[y][x])
					off = false;
		found = off;
	}
	CHECK(found);
	for (int y = 0; y < LIGHTS_H; y++)
		for (int x = 0; x < LIGHTS_W; x++)
			if (press[y][x]) {
				cursor_to(&g, x, y);
				game_key(&g, ' ');
			}
	CHECK(game_solved(&g));
	char buf[96];
	CHECK(game_status(&g, buf, sizeof(buf)) != NULL && buf[0] != '\0');
}

static void test_render(void)
{
	theme_init();
	const struct gui_theme *t = theme_current();
	CHECK(t != NULL);

	for (int k = 0; k < GAME_COUNT; k++) {
		game_start(&g, (enum game_kind)k, 21);
		reset();
		game_render(&screen, &g, 10, 10, 300, 300, t);
		CHECK(changed() > 500);          /* it drew a board, not nothing */

		/* shapes the window can hand it: tiny, negative, and larger than the surface */
		reset();
		game_render(&screen, &g, 0, 0, 1, 1, t);
		reset();
		game_render(&screen, &g, -60, -60, 80, 80, t);
		reset();
		game_render(&screen, &g, -200, -200, W * 3, H * 3, t);   /* board bigger than the surface */
		CHECK(changed() > 500);
		reset();
		game_render(&screen, &g, 0, 0, 0, 0, t);
		CHECK(changed() == 0);
		game_render(&screen, NULL, 0, 0, 100, 100, t);
		game_render(NULL, &g, 0, 0, 100, 100, t);
		game_render(&screen, &g, 0, 0, 100, 100, NULL);
	}

	/* a board is redrawn from its state: the same state draws the same pixels */
	game_start(&g, GAME_MINES, 33);
	cursor_to(&g, 2, 2);
	game_key(&g, ' ');
	reset();
	game_render(&screen, &g, 4, 4, 320, 320, t);
	static uint32_t first[W * H];
	memcpy(first, fb, sizeof(fb));
	reset();
	game_render(&screen, &g, 4, 4, 320, 320, t);
	CHECK(memcmp(first, fb, sizeof(fb)) == 0);
}

int main(void)
{
	test_mines();
	test_snake();
	test_lights();
	test_render();
	TEST_DONE();
}
