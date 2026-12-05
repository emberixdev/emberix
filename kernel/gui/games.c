/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "games.h"
#include "surface.h"
#include "text.h"

/* A xorshift, so a seed is the whole story: the same seed lays out the same board, which is
 * what makes the host tests repeatable. */
static uint32_t rnd(uint32_t *s)
{
	uint32_t x = *s;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	if (x == 0)
		x = 0x9E3779B9u;
	*s = x;
	return x;
}

/* ---------- Minesweeper ---------- */

static int mine_adj(const struct game *g, int x, int y)
{
	int n = 0;
	for (int dy = -1; dy <= 1; dy++)
		for (int dx = -1; dx <= 1; dx++) {
			int nx = x + dx, ny = y + dy;
			if ((dx || dy) && nx >= 0 && nx < MINE_W && ny >= 0 && ny < MINE_H &&
			    g->mine[ny][nx])
				n++;
		}
	return n;
}

static void mines_place(struct game *g, int safe_x, int safe_y)
{
	unsigned placed = 0;
	unsigned guard = 0;
	while (placed < MINE_MINES && guard++ < 10000) {
		int x = (int)(rnd(&g->seed) % MINE_W);
		int y = (int)(rnd(&g->seed) % MINE_H);
		/* the first reveal and its neighbours are never mines */
		if (x >= safe_x - 1 && x <= safe_x + 1 && y >= safe_y - 1 && y <= safe_y + 1)
			continue;
		if (g->mine[y][x])
			continue;
		g->mine[y][x] = 1;
		placed++;
	}
	g->placed = true;
}

static void mines_open(struct game *g, int x, int y)
{
	/* an explicit stack: the kernel has no recursion budget to spare, and the board is 81
	 * cells, so the worst case is bounded and known */
	int stack[MINE_W * MINE_H * 2];
	unsigned sp = 0;
	stack[sp++] = x;
	stack[sp++] = y;
	while (sp >= 2) {
		int cy = stack[--sp];
		int cx = stack[--sp];
		if (cx < 0 || cx >= MINE_W || cy < 0 || cy >= MINE_H)
			continue;
		if (g->open[cy][cx] || g->flag[cy][cx])
			continue;
		g->open[cy][cx] = 1;
		g->opened++;
		if (g->mine[cy][cx]) {
			g->dead = true;
			return;
		}
		if (mine_adj(g, cx, cy) != 0)
			continue;
		if (sp + 16 > sizeof(stack) / sizeof(stack[0]))
			continue;
		for (int dy = -1; dy <= 1; dy++)
			for (int dx = -1; dx <= 1; dx++) {
				if (!dx && !dy)
					continue;
				stack[sp++] = cx + dx;
				stack[sp++] = cy + dy;
			}
	}
	if (g->opened == MINE_W * MINE_H - MINE_MINES)
		g->won = true;
}

/* The two things a press on a cell can do. Both are used by the keyboard and by the mouse,
 * so a click and a space are the same action on the same cell. */
static void mines_reveal(struct game *g, int x, int y)
{
	if (g->flag[y][x] || g->open[y][x])
		return;
	if (!g->placed)
		mines_place(g, x, y);
	mines_open(g, x, y);
	if (g->dead)
		for (int r = 0; r < MINE_H; r++)
			for (int c = 0; c < MINE_W; c++)
				if (g->mine[r][c])
					g->open[r][c] = 1;
}

static void mines_flag(struct game *g, int x, int y)
{
	if (g->open[y][x])
		return;
	g->flag[y][x] = !g->flag[y][x];
	if (g->flag[y][x])
		g->flags++;
	else if (g->flags)
		g->flags--;
}

static void mines_key(struct game *g, char c)
{
	if (c == 'r') {
		game_start(g, GAME_MINES, g->seed + 1);
		return;
	}
	if (g->dead || g->won)
		return;
	if (c == 'a' && g->cx > 0)
		g->cx--;
	else if (c == 'd' && g->cx < MINE_W - 1)
		g->cx++;
	else if (c == 'w' && g->cy > 0)
		g->cy--;
	else if (c == 's' && g->cy < MINE_H - 1)
		g->cy++;
	else if (c == 'f')
		mines_flag(g, g->cx, g->cy);
	else if (c == ' ')
		mines_reveal(g, g->cx, g->cy);
}

/* ---------- Snake ---------- */

static void snake_food(struct game *g)
{
	unsigned guard = 0;
	for (;;) {
		int x = (int)(rnd(&g->seed) % SNAKE_W);
		int y = (int)(rnd(&g->seed) % SNAKE_H);
		bool busy = false;
		for (unsigned i = 0; i < g->len; i++)
			if (g->body_x[i] == x && g->body_y[i] == y)
				busy = true;
		if (!busy || guard++ > 1000) {
			g->food_x = (int8_t)x;
			g->food_y = (int8_t)y;
			return;
		}
	}
}

static void snake_key(struct game *g, char c)
{
	if (c == 'r') {
		game_start(g, GAME_SNAKE, g->seed + 1);
		return;
	}
	if (g->dead)
		return;
	int dx = g->dir_x, dy = g->dir_y;
	if (c == 'a') { dx = -1; dy = 0; }
	else if (c == 'd') { dx = 1; dy = 0; }
	else if (c == 'w') { dx = 0; dy = -1; }
	else if (c == 's') { dx = 0; dy = 1; }
	else
		return;
	/* no turning back into your own neck */
	if ((int)dx == -g->dir_x && (int)dy == -g->dir_y && g->len > 1)
		return;
	g->dir_x = (int8_t)dx;
	g->dir_y = (int8_t)dy;
	int nx = g->body_x[0] + dx, ny = g->body_y[0] + dy;
	if (nx < 0 || nx >= SNAKE_W || ny < 0 || ny >= SNAKE_H) {
		g->dead = true;
		return;
	}
	bool eat = (nx == g->food_x && ny == g->food_y);
	unsigned limit = eat ? g->len : g->len - 1;
	for (unsigned i = 0; i < limit; i++)
		if (g->body_x[i] == nx && g->body_y[i] == ny) {
			g->dead = true;
			return;
		}
	if (eat && g->len < SNAKE_MAX) {
		g->len++;
		g->score += 10;
	} else if (eat) {
		g->score += 10;
	}
	/* move: the body follows the head, so the tail's cell frees up unless it just ate */
	for (unsigned i = g->len - 1; i > 0; i--) {
		g->body_x[i] = g->body_x[i - 1];
		g->body_y[i] = g->body_y[i - 1];
	}
	g->body_x[0] = (int8_t)nx;
	g->body_y[0] = (int8_t)ny;
	g->steps++;
	if (eat)
		snake_food(g);
}

/* ---------- Lights Out ---------- */

static void lights_press(struct game *g, int x, int y)
{
	static const int dx[5] = { 0, -1, 1, 0, 0 };
	static const int dy[5] = { 0, 0, 0, -1, 1 };
	for (int i = 0; i < 5; i++) {
		int nx = x + dx[i], ny = y + dy[i];
		if (nx >= 0 && nx < LIGHTS_W && ny >= 0 && ny < LIGHTS_H)
			g->on[ny][nx] = !g->on[ny][nx];
	}
	g->moves++;
}

static void lights_key(struct game *g, char c)
{
	if (c == 'r') {
		game_start(g, GAME_LIGHTS, g->seed + 1);
		return;
	}
	if (game_solved(g))
		return;
	if (c == 'a' && g->cx > 0)
		g->cx--;
	else if (c == 'd' && g->cx < LIGHTS_W - 1)
		g->cx++;
	else if (c == 'w' && g->cy > 0)
		g->cy--;
	else if (c == 's' && g->cy < LIGHTS_H - 1)
		g->cy++;
	else if (c == ' ')
		lights_press(g, g->cx, g->cy);
}

/* ---------- the canonical state line ---------- */

/* Every field the other side of the comparison can see, in one order, with no spaces to
 * disagree about: the twin in core/lua/games writes the same line from the same state. */
size_t game_state_dump(const struct game *g, char *buf, size_t cap)
{
	if (!g || !buf || cap == 0)
		return 0;
	size_t n = 0;
#define APPEND(...) do { \
	if (n + 1 < cap) { \
		int w_ = ksnprintf(buf + n, cap - n, __VA_ARGS__); \
		if (w_ > 0) \
			n += (size_t)w_; \
		if (n + 1 >= cap) \
			n = cap - 1; \
	} \
} while (0)

	switch (g->kind) {
	case GAME_MINES:
		APPEND("mines seed=%08x cx=%d cy=%d placed=%d opened=%d flags=%d dead=%d won=%d mines=",
		       (unsigned)g->seed, g->cx, g->cy, g->placed ? 1 : 0, (int)g->opened,
		       (int)g->flags, g->dead ? 1 : 0, g->won ? 1 : 0);
		for (int y = 0; y < MINE_H; y++)
			for (int x = 0; x < MINE_W; x++)
				APPEND("%d", g->mine[y][x] ? 1 : 0);
		APPEND(" open=");
		for (int y = 0; y < MINE_H; y++)
			for (int x = 0; x < MINE_W; x++)
				APPEND("%d", g->open[y][x] ? 1 : 0);
		APPEND(" flag=");
		for (int y = 0; y < MINE_H; y++)
			for (int x = 0; x < MINE_W; x++)
				APPEND("%d", g->flag[y][x] ? 1 : 0);
		break;
	case GAME_SNAKE:
		APPEND("snake seed=%08x len=%d dx=%d dy=%d fx=%d fy=%d score=%d steps=%d dead=%d body=",
		       (unsigned)g->seed, (int)g->len, (int)g->dir_x, (int)g->dir_y,
		       (int)g->food_x, (int)g->food_y, (int)g->score, (int)g->steps,
		       g->dead ? 1 : 0);
		for (unsigned i = 0; i < g->len; i++)
			APPEND(i ? ",%d,%d" : "%d,%d", (int)g->body_x[i], (int)g->body_y[i]);
		break;
	case GAME_LIGHTS:
		APPEND("lights seed=%08x moves=%d cx=%d cy=%d on=", (unsigned)g->seed,
		       (int)g->moves, g->cx, g->cy);
		for (int y = 0; y < LIGHTS_H; y++)
			for (int x = 0; x < LIGHTS_W; x++)
				APPEND("%d", g->on[y][x] ? 1 : 0);
		break;
	default:
		APPEND("game kind=%d", (int)g->kind);
		break;
	}
#undef APPEND
	if (n < cap)
		buf[n] = '\0';
	return n;
}

/* ---------- the shared front door ---------- */

const char *game_name(enum game_kind kind)
{
	switch (kind) {
	case GAME_MINES: return "Minesweeper";
	case GAME_SNAKE: return "Snake";
	case GAME_LIGHTS: return "Lights Out";
	default: return "Game";
	}
}

void game_start(struct game *g, enum game_kind kind, uint32_t seed)
{
	if (!g)
		return;
	memset(g, 0, sizeof(*g));
	g->kind = kind;
	g->seed = seed ? seed : 0x1234567u;
	g->cx = 4;
	g->cy = 4;
	if (kind == GAME_SNAKE) {
		g->len = 3;
		g->dir_x = 1;
		g->body_x[0] = 4; g->body_y[0] = 6;
		g->body_x[1] = 3; g->body_y[1] = 6;
		g->body_x[2] = 2; g->body_y[2] = 6;
		snake_food(g);
	} else if (kind == GAME_LIGHTS) {
		/* a puzzle made by pressing: every position made this way can be pressed back out */
		for (int i = 0; i < 8; i++) {
			int x = (int)(rnd(&g->seed) % LIGHTS_W);
			int y = (int)(rnd(&g->seed) % LIGHTS_H);
			lights_press(g, x, y);
		}
		g->moves = 0;
		bool any = false;
		for (int y = 0; y < LIGHTS_H; y++)
			for (int x = 0; x < LIGHTS_W; x++)
				if (g->on[y][x])
					any = true;
		if (!any)
			lights_press(g, 0, 0);
		g->cx = 2;
		g->cy = 2;
	}
}

void game_key(struct game *g, char c)
{
	if (!g)
		return;
	switch (g->kind) {
	case GAME_MINES: mines_key(g, c); break;
	case GAME_SNAKE: snake_key(g, c); break;
	case GAME_LIGHTS: lights_key(g, c); break;
	default: break;
	}
}

bool game_over(const struct game *g)
{
	if (!g)
		return false;
	if (g->kind == GAME_MINES)
		return g->dead;
	if (g->kind == GAME_SNAKE)
		return g->dead;
	return false;
}

bool game_solved(const struct game *g)
{
	if (!g)
		return false;
	if (g->kind == GAME_MINES)
		return g->won;
	if (g->kind == GAME_LIGHTS) {
		for (int y = 0; y < LIGHTS_H; y++)
			for (int x = 0; x < LIGHTS_W; x++)
				if (g->on[y][x])
					return false;
		return true;
	}
	return false;
}

const char *game_status(const struct game *g, char *buf, size_t cap)
{
	if (!g || !buf || cap == 0)
		return "";
	buf[0] = '\0';
	if (g->kind == GAME_MINES) {
		unsigned left = g->flags < MINE_MINES ? MINE_MINES - g->flags : 0;
		if (g->dead)
			ksnprintf(buf, cap, "Boom. r restarts.");
		else if (g->won)
			ksnprintf(buf, cap, "Cleared in %u opens. r restarts.", g->opened);
		else
			ksnprintf(buf, cap, "%u mines left, %u opened", left, g->opened);
	} else if (g->kind == GAME_SNAKE) {
		if (g->dead)
			ksnprintf(buf, cap, "Dead at %u. r restarts.", g->score);
		else
			ksnprintf(buf, cap, "score %u, length %u, %u steps", g->score, g->len,
				  g->steps);
	} else {
		if (game_solved(g))
			ksnprintf(buf, cap, "Solved in %u presses. r restarts.", g->moves);
		else
			ksnprintf(buf, cap, "%u presses, space flips a cross", g->moves);
	}
	return buf;
}

/* ---------- drawing ---------- */

/* The eight classic mine colours, then a red for a mine and the theme's own greys. */
static uint32_t mine_digit_colour(int n)
{
	static const uint32_t c[9] = {
		0x000000u, 0x0000FFu, 0x008000u, 0xFF0000u, 0x000080u,
		0x800000u, 0x008080u, 0x000000u, 0x808080u,
	};
	return c[n >= 0 && n <= 8 ? n : 0];
}

static void draw_digit(struct surface *s, int cx, int cy, int cell, int n, uint32_t colour)
{
	char buf[2] = { (char)('0' + n), '\0' };
	int w = fnt_width(&font_mono, buf, 1);
	int h = font_mono.line_height;
	fnt_draw(s, &font_mono, cx + (cell - w) / 2, cy + (cell - h) / 2, buf, 1, colour);
}

/* Where the board is drawn, and how big a cell is. The renderer and the click handler both go
 * through this, so a click cannot land on a different cell from the one under the pointer. */
struct board_geom {
	int cell, ox, oy;
};

static struct board_geom board_geom(const struct game *g, int x, int y, int w, int h)
{
	struct board_geom b;
	int cols = MINE_W, rows = MINE_H, max_cell = 34, min_cell = 6;
	if (g->kind == GAME_SNAKE) {
		cols = SNAKE_W;
		rows = SNAKE_H;
		max_cell = 24;
		min_cell = 4;
	} else if (g->kind == GAME_LIGHTS) {
		cols = LIGHTS_W;
		rows = LIGHTS_H;
		max_cell = 48;
		min_cell = 8;
	}
	int cell = (w / cols < h / rows) ? w / cols : h / rows;
	if (cell > max_cell)
		cell = max_cell;
	if (cell < min_cell)
		cell = min_cell;
	int gw = cell * cols, gh = cell * rows;
	b.cell = cell;
	b.ox = x + (w - gw) / 2;
	b.oy = y + (h - gh) / 2;
	return b;
}

/* The cell under a point, in the board's own coordinates. False when the point is off the board
 * (in the margin the board is centred in). */
static bool board_cell(const struct game *g, int px, int py, int w, int h, int *cx, int *cy)
{
	struct board_geom b = board_geom(g, 0, 0, w, h);
	int cols = g->kind == GAME_SNAKE ? SNAKE_W : g->kind == GAME_LIGHTS ? LIGHTS_W : MINE_W;
	int rows = g->kind == GAME_SNAKE ? SNAKE_H : g->kind == GAME_LIGHTS ? LIGHTS_H : MINE_H;
	int dx = px - b.ox, dy = py - b.oy;
	if (dx < 0 || dy < 0 || dx >= cols * b.cell || dy >= rows * b.cell)
		return false;
	*cx = dx / b.cell;
	*cy = dy / b.cell;
	return true;
}

bool game_click(struct game *g, int x, int y, int w, int h, bool right)
{
	if (!g || w <= 0 || h <= 0)
		return false;
	int cx = 0, cy = 0;
	if (!board_cell(g, x, y, w, h, &cx, &cy))
		return false;
	if (g->kind == GAME_SNAKE)
		return false;            /* Snake is a keyboard game: a click is not a turn */
	if (g->kind == GAME_MINES) {
		if (g->dead || g->won)
			return false;
		g->cx = cx;
		g->cy = cy;
		if (right)
			mines_flag(g, cx, cy);
		else
			mines_reveal(g, cx, cy);
		return true;
	}
	if (g->dead || g->won || game_solved(g))
		return false;
	g->cx = cx;
	g->cy = cy;
	lights_press(g, cx, cy);
	return true;
}

static void render_mines(struct surface *s, const struct game *g, int x, int y, int w, int h,
			 const struct gui_theme *t)
{
	struct board_geom geom = board_geom(g, x, y, w, h);
	int cell = geom.cell;
	int ox = geom.ox, oy = geom.oy;
	for (int r = 0; r < MINE_H; r++)
		for (int c = 0; c < MINE_W; c++) {
			int px = ox + c * cell, py = oy + r * cell;
			if (g->open[r][c]) {
				gui_fill_rect(s, px, py, cell, cell, t->window_bg);
				gui_frame(s, px, py, cell, cell, t->frame);
				if (g->mine[r][c]) {
					int m = cell / 3;
					gui_fill_rect(s, px + m, py + m, cell - 2 * m,
						      cell - 2 * m, 0xC00000u);
				} else {
					int n = mine_adj(g, c, r);
					if (n)
						draw_digit(s, px, py, cell, n,
							   mine_digit_colour(n));
				}
			} else {
				gui_round_rect(s, px + 1, py + 1, cell - 2, cell - 2, 3,
					       t->button_hi, t->button_lo, 255, GUI_CORNER_ALL);
				if (g->flag[r][c]) {
					int m = cell / 4;
					gui_fill_rect(s, px + m, py + m, cell - 2 * m,
						      cell - 2 * m, t->accent);
				}
			}
			if (c == g->cx && r == g->cy)
				gui_frame(s, px, py, cell, cell, t->accent);
		}
}

static void render_snake(struct surface *s, const struct game *g, int x, int y, int w, int h,
			 const struct gui_theme *t)
{
	struct board_geom geom = board_geom(g, x, y, w, h);
	int cell = geom.cell;
	int gw = cell * SNAKE_W, gh = cell * SNAKE_H;
	int ox = geom.ox, oy = geom.oy;
	gui_fill_rect(s, ox, oy, gw, gh, t->window_bg);
	gui_frame(s, ox, oy, gw, gh, t->frame);
	uint32_t body = gui_mix(t->accent, t->window_bg, 2, 5);
	for (unsigned i = 0; i < g->len; i++)
		gui_fill_rect(s, ox + g->body_x[i] * cell, oy + g->body_y[i] * cell,
			      cell - 1, cell - 1, i == 0 ? t->accent : body);
	gui_fill_rect(s, ox + g->food_x * cell + 1, oy + g->food_y * cell + 1, cell - 2,
		      cell - 2, 0xC00000u);
}

static void render_lights(struct surface *s, const struct game *g, int x, int y, int w, int h,
			  const struct gui_theme *t)
{
	struct board_geom geom = board_geom(g, x, y, w, h);
	int cell = geom.cell;
	int ox = geom.ox, oy = geom.oy;
	for (int r = 0; r < LIGHTS_H; r++)
		for (int c = 0; c < LIGHTS_W; c++) {
			int px = ox + c * cell, py = oy + r * cell;
			uint32_t on = g->on[r][c] ? t->accent : t->button_lo;
			gui_round_rect(s, px + 2, py + 2, cell - 4, cell - 4, 6,
				       g->on[r][c] ? on : t->button_hi, on, 255, GUI_CORNER_ALL);
			if (c == g->cx && r == g->cy)
				gui_frame(s, px, py, cell, cell, t->window_text);
		}
}

void game_render(struct surface *s, const struct game *g, int x, int y, int w, int h,
		 const struct gui_theme *t)
{
	if (!s || !g || !t || w <= 0 || h <= 0)
		return;
	int k0 = s->cx0, k1 = s->cy0, k2 = s->cx1, k3 = s->cy1;
	surf_clip_push_intersect(s, x, y, w, h);
	switch (g->kind) {
	case GAME_MINES: render_mines(s, g, x, y, w, h, t); break;
	case GAME_SNAKE: render_snake(s, g, x, y, w, h, t); break;
	case GAME_LIGHTS: render_lights(s, g, x, y, w, h, t); break;
	default: break;
	}
	surf_clip_restore(s, k0, k1, k2, k3);
}
