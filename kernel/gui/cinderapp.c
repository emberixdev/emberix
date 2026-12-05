/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A Cinder app from the tree, running in its own window.
 *
 * The app's output goes into the window's own line buffer through the machine's output sink, so
 * the window shows exactly what the app printed - no reformatting, no invented lines. The one
 * line that is not the app's is the sentence the machine stopped with, printed after the output
 * that led to it.
 *
 * There is one machine, because it is 60 KB of fixed pools and a desktop does not need two apps
 * printing at the same instant: a run happens when a window opens or when the user presses Enter,
 * and it is over before the window is drawn. Each window keeps its own captured output, so two
 * Cinder windows on the screen still show their own app's result.
 */
#include <kernel.h>
#include "cinderapp.h"
#include "../fs/vfs.h"
#include "../cinder/cinder.h"
#include "wm.h"
#include "text.h"
#include "ember.h"

/* A compiled app is a header, its constant pool and its code; the machine's own limit on code is
 * CI_CODE_BYTES, so this holds any file the machine can accept. */
#define CAPP_MAX_BYTES 24576

static struct cinder machine;
static uint8_t app_bytes[CAPP_MAX_BYTES];

struct capp_sink {
	struct app *a;
	unsigned col;
	bool overflow;
};

static void sink_put(struct capp_sink *s, char c)
{
	struct app *a = s->a;
	if (c == '\r')
		return;
	if (c == '\n') {
		s->col = 0;
		if (a->nlines + 1 >= EDIT_MAX_LINES) {
			s->overflow = true;
			return;
		}
		a->nlines++;
		a->text[a->nlines][0] = '\0';
		return;
	}
	if (c == '\t')
		c = ' ';
	if (s->col + 1 >= EDIT_COLS) {
		/* a line that does not fit starts the next one, so nothing is silently dropped */
		if (a->nlines + 1 >= EDIT_MAX_LINES) {
			s->overflow = true;
			return;
		}
		a->nlines++;
		a->text[a->nlines][0] = '\0';
		s->col = 0;
	}
	a->text[a->nlines][s->col++] = c;
	a->text[a->nlines][s->col] = '\0';
}

static void sink_text(struct capp_sink *s, const char *text)
{
	for (const char *p = text; *p; p++)
		sink_put(s, *p);
}

static void sink_write(void *ctx, const char *text, size_t len)
{
	struct capp_sink *s = ctx;
	for (size_t i = 0; i < len; i++)
		sink_put(s, text[i]);
}

static void capp_clear(struct app *a)
{
	a->nlines = 0;
	a->top = 0;
	a->steps = 0;
	a->error = NULL;
	memset(a->text, 0, sizeof(a->text));
}

static void capp_run(struct app *a)
{
	capp_clear(a);
	size_t size = vfs_size(a->node);
	if (size == 0) {
		a->error = "the file is empty";
	} else if (size > sizeof(app_bytes)) {
		a->error = "the file is larger than this build can load";
	}
	ember_init(&a->ember);
	a->pending_key = 0;
	a->pending_cx = a->pending_cy = -1;
	struct capp_sink sink = { a, 0, false };
	if (!a->error) {
		size_t got = vfs_read(a->node, 0, app_bytes, size);
		/* a headless Ember run: text goes to the window, drawing calls are only counted, and a
		 * program that drew is a graphical one and is run per frame from now on */
		machine.out.write = sink_write;
		machine.out.ctx = &sink;
		if (!ember_run(&machine, &a->ember, app_bytes, got)) {
			a->steps = (unsigned)machine.steps;
			a->error = cinder_error(&machine);
		} else {
			a->steps = (unsigned)machine.steps;
		}
		a->graphic = a->ember.draw_calls > 0;
		ember_init(&a->ember);
		a->pending_cx = a->pending_cy = -1;
	}
	if (a->graphic && !a->error) {
		a->nlines = 1;
		a->text[0][0] = '\0';
		return;
	}
	if (a->error) {
		/* the sentence goes after the output, on its own line */
		sink_put(&sink, '\n');
		sink_text(&sink, "stopped: ");
		sink_text(&sink, a->error);
		sink_put(&sink, '\n');
	}
	if (sink.overflow) {
		sink_text(&sink, "... more output than this window holds\n");
	}
	/* an app's output is read from its end, the way a console shows it: the last thing it said
	 * is what the window shows first, and the arrows walk back through the rest */
	struct wm_window *w = wm_find(a->win);
	unsigned rows = w ? wm_visible_rows(w) : 0;
	if (rows && a->nlines > rows)
		a->top = a->nlines - rows;
	if (a->nlines == 0 || (a->nlines == 1 && a->text[0][0] == '\0')) {
		a->nlines = 1;
		ksnprintf(a->text[0], EDIT_COLS + 1, "(no output)");
	}
}

static void capp_title(struct app *a, char *out, size_t cap)
{
	const char *name = a->path;
	for (const char *p = a->path; *p; p++)
		if (*p == '/')
			name = p + 1;
	ksnprintf(out, cap, "Cinder - %s", *name ? name : "app");
}

/* A graphical app is run once per paint with whatever event is waiting. The surface is the
 * window's own, so the program cannot draw outside it. */
static void capp_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	struct app *a = ctx;
	if (!a || a->kind != APP_CINDER || !a->graphic)
		return;
	struct ember_ctx *e = &a->ember;
	e->s = s;
	e->x = x;
	e->y = y;
	e->w = w;
	e->h = h;
	e->key = a->pending_key;
	e->clickx = a->pending_cx;
	e->clicky = a->pending_cy;
	a->pending_key = 0;
	a->pending_cx = a->pending_cy = -1;
	size_t size = vfs_size(a->node);
	if (!a->error && size > 0 && size <= sizeof(app_bytes)) {
		/* the shared buffer is re-read each frame: two graphical windows share one machine */
		size_t got = vfs_read(a->node, 0, app_bytes, size);
		machine.out.write = NULL;
		machine.out.ctx = NULL;
		if (!ember_run(&machine, e, app_bytes, got))
			a->error = cinder_error(&machine);
		a->steps = (unsigned)machine.steps;
	}
	if (a->error)
		font_text_draw(s, x + 4, y + 4, a->error, strlen(a->error), 0xFF8080u);
	e->s = NULL;
}

static void capp_clicked(void *ctx, int cx, int cy)
{
	struct app *a = ctx;
	if (a && a->kind == APP_CINDER && a->graphic) {
		a->pending_cx = cx;
		a->pending_cy = cy;
	}
}

void cinderapp_redraw(struct app *a)
{
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return;
	char title[64];
	capp_title(a, title, sizeof(title));
	wm_set_title(w, title);
	wm_clear(w);
	if (a->graphic) {
		wm_set_paint(w, capp_paint, a);
		wm_set_click(w, capp_clicked, a);
		char st[96];
		ksnprintf(st, sizeof(st), "Ember: %s runs once per frame. Arrows, keys and clicks reach it.",
			  a->path[0] ? a->path : "the app");
		wm_set_status(st);
		return;
	}
	unsigned rows = wm_visible_rows(w);
	if (!rows)
		return;
	if (a->nlines > rows && a->top > a->nlines - rows)
		a->top = a->nlines - rows;
	for (unsigned r = 0; r < rows; r++) {
		unsigned idx = a->top + r;
		if (idx >= a->nlines)
			break;
		wm_write_line(w, a->text[idx]);
	}
	char status[96];
	if (a->error)
		ksnprintf(status, sizeof(status), "Cinder: stopped after %u steps - %s", a->steps,
			  a->error);
	else
		ksnprintf(status, sizeof(status), "Cinder: %s ran %u steps. Enter runs it again.",
			  a->path[0] ? a->path : "the app", a->steps);
	wm_set_status(status);
}

bool cinderapp_special(struct app *a, enum gui_key k)
{
	struct wm_window *w = wm_find(a->win);
	if (!w)
		return false;
	unsigned rows = wm_visible_rows(w);
	if (a->graphic) {
		int code = 0;
		if (k == GUI_KEY_UP)
			code = EK_UP;
		else if (k == GUI_KEY_DOWN)
			code = EK_DOWN;
		else if (k == GUI_KEY_LEFT)
			code = EK_LEFT;
		else if (k == GUI_KEY_RIGHT)
			code = EK_RIGHT;
		else if (k == GUI_KEY_ENTER)
			code = EK_ENTER;
		else if (k == GUI_KEY_F5) {
			capp_run(a);
			cinderapp_redraw(a);
			return true;
		}
		if (!code)
			return false;
		a->pending_key = code;
		cinderapp_redraw(a);
		return true;
	}
	if (k == GUI_KEY_ENTER || k == GUI_KEY_F5) {
		capp_run(a);
		cinderapp_redraw(a);
		return true;
	}
	if (k == GUI_KEY_UP && a->top > 0) {
		a->top--;
		cinderapp_redraw(a);
		return true;
	}
	if (k == GUI_KEY_DOWN && rows && a->top + rows < a->nlines) {
		a->top++;
		cinderapp_redraw(a);
		return true;
	}
	if ((k == GUI_KEY_PAGEUP || k == GUI_KEY_PAGEDOWN) && rows > 1) {
		unsigned step = rows - 1;
		if (k == GUI_KEY_PAGEUP)
			a->top = a->top > step ? a->top - step : 0;
		else if (a->top + step + rows <= a->nlines)
			a->top += step;
		else
			a->top = a->nlines > rows ? a->nlines - rows : 0;
		cinderapp_redraw(a);
		return true;
	}
	return false;
}

struct app *app_open_cinder(int node)
{
	if (node < 0)
		return NULL;
	struct app *a = apps_open(APP_CINDER);
	if (!a)
		return NULL;
	struct wm_window *w = wm_open("Cinder", 60, WM_TOP_BAR + 24, 560, 480, 0, false);
	if (!w) {
		apps_discard(a);
		return NULL;
	}
	a->win = w->id;
	a->node = node;
	vfs_path(node, a->path, sizeof(a->path));
	capp_run(a);
	cinderapp_redraw(a);
	return a;
}
