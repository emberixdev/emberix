/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The C games' state after every key of a scripted sequence, one canonical line each, written to
 * a file that tests/lua/test_games_dump.lua has to reproduce from the Cinder twins.
 *
 * The two test suites already check each version's rules on its own (tests/test_games.c for C,
 * tests/lua/test_games.lua for Cinder). This one asks the question neither can: do the two
 * versions play the *same* game? Same seeds, same keys, and after every key the same state line -
 * the cursor, the mines, what is open and flagged, the snake's body and food, the Lights Out grid.
 *
 * usage: gamesdump [out-file]
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/gui/games.h"
#include "harness.h"

static const uint32_t seeds[] = { 1, 7, 42 };

/* The same three strings live in tests/lua/test_games_dump.lua; the space is a reveal press. */
static const char *keys[GAME_COUNT] = {
	"sdddfwa  ddffrs  w",           /* Minesweeper: move, flag, open, restart */
	"ddwwssaa ddddsswwaa  r",       /* Snake: turns, a wall or two, restart */
	"ss  dd  ww  aa    r",          /* Lights Out: move and press, restart */
};

int main(int argc, char **argv)
{
	const char *out = argc > 1 ? argv[1] : "build/gen/games_dump_c.txt";
	FILE *f = fopen(out, "w");
	CHECK(f != NULL);
	if (!f)
		TEST_DONE();

	static char buf[1024];
	unsigned lines = 0;
	for (unsigned s = 0; s < sizeof(seeds) / sizeof(seeds[0]); s++) {
		for (int k = 0; k < GAME_COUNT; k++) {
			struct game g;
			game_start(&g, (enum game_kind)k, seeds[s]);
			game_state_dump(&g, buf, sizeof(buf));
			CHECK(buf[0] != '\0');
			fprintf(f, "%s\n", buf);
			lines++;
			for (const char *p = keys[k]; *p; p++) {
				game_key(&g, *p);
				game_state_dump(&g, buf, sizeof(buf));
				CHECK(buf[0] != '\0');
				fprintf(f, "%s\n", buf);
				lines++;
			}
		}
	}
	CHECK(fclose(f) == 0);
	printf("  wrote %u state lines to %s\n", lines, out);
	TEST_DONE();
}
