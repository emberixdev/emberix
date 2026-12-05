/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Spark gui.* calls, driven the way an app drives them.
 *
 * This is the seam between the kernel core and the window manager, so the test goes through the
 * ops table the dispatch uses - open, clear, colour, rect, text, event, close - and then looks at
 * the pixels the desktop would draw, and at the click the window manager delivers through its own
 * hook. A handle that belongs to nobody is refused rather than guessed, the fifth app is refused
 * rather than written past the array, and a frame's commands are forgotten by the next clear.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <emberix/spark_gui.h>
#include "../kernel/gui/sparkgui.h"
#include "../kernel/gui/wm.h"
#include "../kernel/gui/theme.h"
#include "../kernel/gui/surface.h"
#include "harness.h"

/* The kernel core owns this variable; on the host the test stands in for it. */
const struct spark_gui_ops *spark_gui;

int main(void)
{
	uint32_t *fb = malloc(800 * 600 * 4);
	if (!fb) {
		printf("test_sparkgui: no memory\n");
		return 1;
	}
	struct surface s;
	surf_init(&s, fb, 800, 600, 800);
	theme_init();
	wm_init(800, 600);

	/* with no window manager installed every call says so instead of pretending */
	CHECK(spark_gui == NULL);
	sparkgui_install();
	CHECK(spark_gui != NULL);

	/* an app opens a window, and the window belongs to that app */
	int64_t win = spark_gui->open(7, "Cinder", 260, 160);
	CHECK(win > 0);
	struct wm_window *w = wm_find((int)win);
	CHECK(w != NULL);
	CHECK(w->owner == 7);
	CHECK(!strcmp(w->title, "Cinder"));
	CHECK(sparkgui_open_windows() == 1);

	/* one frame: clear, set the colour, a rectangle, a line of text */
	CHECK(spark_gui->clear(win));
	CHECK(spark_gui->colour(win, 0x00FF00u));
	CHECK(spark_gui->rect(win, 10, 10, 40, 20));
	CHECK(spark_gui->text(win, 10, 40, "hello"));
	wm_render(&s);
	int cx = 0, cy = 0, cw = 0, ch = 0;
	wm_content_rect(w, &cx, &cy, &cw, &ch);
	CHECK(cw > 60 && ch > 60);
	CHECK(fb[(size_t)(cy + 15) * 800 + (size_t)cx + 30] == 0x0000FF00u);   /* the rect */
	CHECK(fb[(size_t)(cy + 5) * 800 + (size_t)cx + 5] != 0x0000FF00u);     /* outside it */

	/* a click on the window arrives through the window manager's own hook */
	wm_mouse_move(cx + 12, cy + 14);
	wm_mouse_buttons(cx + 12, cy + 14, true, false);
	wm_mouse_buttons(cx + 12, cy + 14, false, false);
	uint64_t value = 0;
	CHECK(spark_gui->event(win, 0, &value) == 1);
	CHECK((int)(value >> 16) == 12);
	CHECK((int)(value & 0xFFFFu) == 14);
	CHECK(spark_gui->event(win, 0, &value) == 0);          /* delivered once, not for ever */

	/* a clear forgets the frame: the rectangle is gone from the next render */
	CHECK(spark_gui->clear(win));
	wm_render(&s);
	CHECK(fb[(size_t)(cy + 15) * 800 + (size_t)cx + 30] != 0x0000FF00u);

	/* a handle that is nobody's is refused, not guessed */
	CHECK(!spark_gui->rect(win + 100, 0, 0, 4, 4));
	CHECK(!spark_gui->colour(win + 100, 0xFFFFFFu));
	CHECK(!spark_gui->text(win + 100, 0, 0, "x"));
	CHECK(!spark_gui->clear(win + 100));
	CHECK(spark_gui->event(win + 100, 0, &value) == -1);
	CHECK(!spark_gui->close(win + 100));

	/* closing the window frees the slot */
	CHECK(spark_gui->close(win));
	CHECK(wm_find((int)win) == NULL);
	CHECK(sparkgui_open_windows() == 0);

	/* more apps than there are slots: the extras are refused, nothing is written past the end */
	int64_t ids[6];
	for (int i = 0; i < 6; i++)
		ids[i] = spark_gui->open(1, "many", 60, 60);
	for (int i = 0; i < 4; i++)
		CHECK(ids[i] > 0);
	CHECK(ids[4] == 0);
	CHECK(ids[5] == 0);
	CHECK(sparkgui_open_windows() == 4);
	for (int i = 0; i < 4; i++)
		CHECK(spark_gui->close(ids[i]));
	CHECK(sparkgui_open_windows() == 0);

	/* a title longer than the manager's buffer is cut, not overflowed */
	char big[200];
	for (size_t i = 0; i < sizeof(big) - 1; i++)
		big[i] = 'T';
	big[sizeof(big) - 1] = '\0';
	int64_t longwin = spark_gui->open(2, big, 80, 80);
	CHECK(longwin > 0);
	CHECK(strlen(wm_find((int)longwin)->title) == WM_TITLE_MAX);
	CHECK(spark_gui->close(longwin));

	/* a frame that asks for more commands than fit fills its list and drops the rest */
	int64_t busy = spark_gui->open(3, "busy", 80, 80);
	CHECK(busy > 0);
	unsigned drawn = 0;
	while (spark_gui->rect(busy, 0, 0, 2, 2))
		drawn++;
	CHECK(drawn == 64);
	CHECK(!spark_gui->rect(busy, 0, 0, 2, 2));
	CHECK(spark_gui->clear(busy));
	CHECK(spark_gui->rect(busy, 0, 0, 2, 2));              /* a clear makes room again */
	CHECK(spark_gui->close(busy));

	free(fb);
	TEST_DONE();
}
