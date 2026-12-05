/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Three small games for the desktop: Minesweeper, Snake and Lights Out.
 *
 * Each is a state machine with no allocation and no floating point, so the same code runs in
 * the kernel and on the host, where tests/test_games.c drives it and reads the pixels back.
 * The rules are also written in Cinder, in core/lua/games, and exercised by
 * tests/lua/test_games.lua: that is the scripting-language version of the same three games,
 * which is what M7's Shape Manager will run. Until it lands, the desktop runs this C version.
 */
#ifndef GUI_GAMES_H
#define GUI_GAMES_H

#include "surface.h"
#include "theme.h"

enum game_kind {
	GAME_MINES = 0,
	GAME_SNAKE,
	GAME_LIGHTS,
	GAME_COUNT,
};

#define MINE_W     9
#define MINE_H     9
#define MINE_MINES 10

#define SNAKE_W    16
#define SNAKE_H    12
#define SNAKE_MAX  96

#define LIGHTS_W   5
#define LIGHTS_H   5

struct game {
	enum game_kind kind;
	uint32_t seed;

	/* Minesweeper. The mines are placed on the first reveal, so the first click is safe. */
	uint8_t mine[MINE_H][MINE_W];
	uint8_t open[MINE_H][MINE_W];
	uint8_t flag[MINE_H][MINE_W];
	bool placed;
	unsigned opened;
	unsigned flags;
	bool dead;
	bool won;
	int cx, cy;                       /* the keyboard cursor, shared by all three */

	/* Snake: one step per key press. The desktop loop has no frame clock yet (M7). */
	int8_t body_x[SNAKE_MAX];
	int8_t body_y[SNAKE_MAX];
	unsigned len;
	int8_t dir_x, dir_y;
	int8_t food_x, food_y;
	unsigned score;
	unsigned steps;

	/* Lights Out: every press flips the cell and its four neighbours. */
	uint8_t on[LIGHTS_H][LIGHTS_W];
	unsigned moves;
};

void game_start(struct game *g, enum game_kind kind, uint32_t seed);
/* One key: w/a/s/d or the arrows move, space acts, 'f' flags, 'r' restarts. */
void game_key(struct game *g, char c);
/*
 * One click, in the board rectangle's own coordinates. The board is centred in that rectangle
 * and the cell size is the same one the renderer uses, so the cell acted on is the cell that was
 * drawn under the pointer. `right` flags a mine instead of revealing it. False when the click is
 * off the board, or when the game has no mouse action (Snake is a keyboard game).
 */
bool game_click(struct game *g, int x, int y, int w, int h, bool right);
bool game_over(const struct game *g);
bool game_solved(const struct game *g);
const char *game_name(enum game_kind kind);
/* The one line the window's status shows: score, mines left, moves, or the result. */
const char *game_status(const struct game *g, char *buf, size_t cap);
/*
 * The whole state of a game as one canonical line, so the C version and the Cinder version can
 * be compared after every key of the same scripted sequence (tests/gamesdump.c and
 * tests/lua/test_games_dump.lua hold the two to the same text).
 */
size_t game_state_dump(const struct game *g, char *buf, size_t cap);
/* Draw the board inside the rect, using the theme's colours. */
void game_render(struct surface *s, const struct game *g, int x, int y, int w, int h,
		 const struct gui_theme *t);

#endif
