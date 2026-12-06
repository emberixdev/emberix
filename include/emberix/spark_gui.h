/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The GUI's side of the Spark gui.* calls.
 *
 * Spark itself is in the kernel core, and the kernel core has no window manager: this header is
 * the one seam between them. The GUI fills the table in at start-up; a build without a GUI (the
 * host tests of the Spark layer) leaves it NULL and every gui.* call answers UNSUPPORTED instead
 * of pretending there is a window.
 *
 * The dispatch copies strings out of the Cup's memory before calling here, so a call can never
 * hand the GUI a pointer the app still owns, and the GUI never sees a Cup.
 */
#ifndef EMBERIX_SPARK_GUI_H
#define EMBERIX_SPARK_GUI_H
#include <emberix/types.h>

struct spark_gui_ops {
	/* Open a window for a Cup: the title, and the size the app asked for. Returns the window
	 * handle (> 0) or 0 when there is no room. */
	int64_t (*open)(uint32_t owner, const char *title, int64_t w, int64_t h);
	bool (*close)(int64_t win);
	/* Forget every drawing command: the start of a frame. */
	bool (*clear)(int64_t win);
	/* The colour every following rect is filled with. A rect takes five arguments because the
	 * syscall path carries five; the colour is set once instead of on every rect. */
	bool (*colour)(int64_t win, uint32_t rgb);
	bool (*rect)(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h);
	bool (*text)(int64_t win, int64_t x, int64_t y, const char *text);
	/* The next event for a window: 0 when nothing happened, 1 for a click with the point in
	 * *value as (x << 16) | y, or -1 when the window is not this app's. It never waits: the app
	 * runs inside the desktop's frame, so waiting here would freeze the desktop. */
	int64_t (*event)(int64_t win, int64_t wait_ms, uint64_t *value);

	/* The console: a program that owns the whole screen as characters instead of a window,
	 * which is what a text-mode shell is. One console at a time - a second ask from another
	 * Cup gets 0 - and it is the person's machine first: F10 still leaves the desktop, and a
	 * Cup that dies holding the console loses it. `console_key` never waits: it returns 0 for
	 * nothing, 1 with a character in *value, 2 with a special key (enum kbd_special) in
	 * *value, and -1 when the handle is not this app's. */
	/* (cols, rows, header description or NULL). The description is the band the system draws
	 * above the grid: "logo=<path>", "title=<text>", "machine=<text>", "summary=<text>",
	 * "rule=0|1", one per line. The program describes the band; it never draws it. */
	int64_t (*console)(uint32_t owner, int64_t cols, int64_t rows, const char *header);
	bool (*console_write)(int64_t con, const char *text);
	int64_t (*console_key)(int64_t con, int64_t wait_ms, uint64_t *value);
	bool (*console_release)(int64_t con);
};

/* Set by the GUI at start-up; NULL when the build has no window manager. */
extern const struct spark_gui_ops *spark_gui;

#endif
