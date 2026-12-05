/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The GUI's side of the Spark gui.* calls: how an app owns a window.
 *
 * An app's frame is a short list of drawing commands, and the window manager calls back into this
 * file when it draws the window, so an app never touches a surface and cannot draw outside its
 * content rectangle. Everything is a fixed array: no allocation, a bounded number of apps, a
 * bounded number of commands per frame and a bounded title, so a script that loops for ever
 * asking to draw fills its own list and nothing else.
 *
 * The click hook is the window manager's, so a click arrives here through the same path a person's
 * mouse takes, and gui.event() hands it to the app on its next frame.
 */
#include <kernel.h>
#include <emberix/spark_gui.h>
#include "sparkgui.h"
#include "wm.h"
#include "theme.h"
#include "surface.h"

#define SG_MAX_APPS 4
#define SG_MAX_CMDS 64
#define SG_TEXT_MAX 48
#define SG_WIN_MIN  48
#define SG_WIN_MAX  4000

struct sg_cmd {
	uint8_t kind;              /* 1 = rect, 2 = text */
	int x, y, w, h;
	uint32_t colour;
	char text[SG_TEXT_MAX + 1];
};

struct sg_app {
	bool used;
	int win;
	uint32_t owner;
	unsigned cmds;
	unsigned clicks;           /* clicks waiting for the app */
	int cx, cy;                /* the last click, in content coordinates */
	uint32_t colour;           /* what a rect is filled with */
	struct sg_cmd cmd[SG_MAX_CMDS];
};

static struct sg_app apps[SG_MAX_APPS];

static struct sg_app *find(int64_t win)
{
	for (unsigned i = 0; i < SG_MAX_APPS; i++)
		if (apps[i].used && apps[i].win == (int)win)
			return &apps[i];
	return NULL;
}

static size_t text_len(const char *t)
{
	size_t n = 0;
	while (t && t[n] && n < SG_TEXT_MAX)
		n++;
	return n;
}

/* The window manager's paint callback: replay the app's commands inside the content rectangle it
 * hands us. It is already clipped to that rectangle, so a command outside it simply is not
 * drawn. */
static void sg_paint(struct surface *s, void *ctx, int x, int y, int w, int h)
{
	(void)w;
	(void)h;
	struct sg_app *a = ctx;
	const struct gui_theme *t = theme_current();
	for (unsigned i = 0; i < a->cmds; i++) {
		const struct sg_cmd *c = &a->cmd[i];
		if (c->kind == 1) {
			gui_fill_rect(s, x + c->x, y + c->y, c->w, c->h, c->colour);
		} else if (c->kind == 2) {
			gui_text(s, x + c->x, y + c->y, c->text, text_len(c->text),
				 t->window_text, GUI_TRANSPARENT);
		}
	}
}

/* The window manager's click hook: a click on the window's content, in content coordinates. */
static void sg_click(void *ctx, int cx, int cy)
{
	struct sg_app *a = ctx;
	a->cx = cx;
	a->cy = cy;
	if (a->clicks < 255)
		a->clicks++;
}

static int64_t sg_open(uint32_t owner, const char *title, int64_t w, int64_t h)
{
	if (!title)
		title = "";
	if (w < SG_WIN_MIN)
		w = SG_WIN_MIN;
	if (h < SG_WIN_MIN)
		h = SG_WIN_MIN;
	if (w > SG_WIN_MAX)
		w = SG_WIN_MAX;
	if (h > SG_WIN_MAX)
		h = SG_WIN_MAX;
	for (unsigned i = 0; i < SG_MAX_APPS; i++) {
		if (apps[i].used)
			continue;
		struct wm_window *win = wm_open(title, 40 + (int)i * 28, 40 + (int)i * 28, (int)w,
						(int)h, owner, false);
		if (!win)
			return 0;
		struct sg_app *a = &apps[i];
		memset(a, 0, sizeof(*a));
		a->used = true;
		a->win = win->id;
		a->owner = owner;
		a->colour = theme_current()->accent;
		wm_set_paint(win, sg_paint, a);
		wm_set_click(win, sg_click, a);
		return win->id;
	}
	return 0;
}

static bool sg_close(int64_t win)
{
	struct sg_app *a = find(win);
	if (!a)
		return false;
	int id = a->win;
	memset(a, 0, sizeof(*a));
	return wm_close(id);
}

static bool sg_clear(int64_t win)
{
	struct sg_app *a = find(win);
	if (!a)
		return false;
	a->cmds = 0;
	a->clicks = 0;
	return true;
}

static bool sg_colour(int64_t win, uint32_t rgb)
{
	struct sg_app *a = find(win);
	if (!a)
		return false;
	a->colour = rgb & 0xFFFFFFu;       /* the frame's own colours are opaque */
	return true;
}

static bool sg_rect(int64_t win, int64_t x, int64_t y, int64_t w, int64_t h)
{
	struct sg_app *a = find(win);
	if (!a)
		return false;
	if (a->cmds >= SG_MAX_CMDS)
		return false;                  /* the frame is full: the command is dropped */
	struct sg_cmd *c = &a->cmd[a->cmds++];
	c->kind = 1;
	c->x = (int)x;
	c->y = (int)y;
	c->w = (int)w;
	c->h = (int)h;
	c->colour = a->colour;
	return true;
}

static bool sg_text(int64_t win, int64_t x, int64_t y, const char *text)
{
	struct sg_app *a = find(win);
	if (!a || !text)
		return false;
	if (a->cmds >= SG_MAX_CMDS)
		return false;
	struct sg_cmd *c = &a->cmd[a->cmds++];
	c->kind = 2;
	c->x = (int)x;
	c->y = (int)y;
	size_t n = text_len(text);
	for (size_t i = 0; i < n; i++)
		c->text[i] = text[i];
	c->text[n] = '\0';
	return true;
}

static int64_t sg_event(int64_t win, int64_t wait_ms, uint64_t *value)
{
	(void)wait_ms;                     /* an app runs inside the desktop's frame: it never waits */
	struct sg_app *a = find(win);
	if (!a)
		return -1;
	if (a->clicks == 0)
		return 0;
	a->clicks--;
	if (value)
		*value = ((uint64_t)(uint16_t)a->cx << 16) | (uint16_t)a->cy;
	return 1;
}

static const struct spark_gui_ops ops = {
	sg_open, sg_close, sg_clear, sg_colour, sg_rect, sg_text, sg_event,
};

void sparkgui_install(void)
{
	spark_gui = &ops;
}

unsigned sparkgui_open_windows(void)
{
	unsigned n = 0;
	for (unsigned i = 0; i < SG_MAX_APPS; i++)
		if (apps[i].used)
			n++;
	return n;
}
