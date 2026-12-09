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

/* The band is drawn by conband.c, which needs the framebuffer and the file system, so a host
 * build of this file has none and the hooks are weak. */
extern void conband_show(const char *header) __attribute__((weak));
extern void conband_hide(void) __attribute__((weak));
extern void console_paint(const char *header) __attribute__((weak));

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
	/* Same rule as the window table: the slots are fixed, so the refusal names the limit. */
	kprintf("gui: no app window left: %d Spark apps at once; close one and open another\n",
		SG_MAX_APPS);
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


/* ---- the console: the whole screen as characters, owned by one Cup ---- */
/*
 * A text-mode shell is not a window with text in it: it owns the screen and the keyboard, and
 * that is a different thing from a window. This is the smallest honest version of it. The
 * console writes through the same framebuffer console the boot log uses, so there is one place
 * characters are drawn; ownership is one slot, so a second program cannot take the screen; and
 * keys arrive in a small queue that keyroute fills, which means the person's keyboard still
 * reaches F10 and the desktop keeps running underneath.
 */
#define SG_CON_KEYS 32

static struct {
	bool owned;
	uint32_t owner;
	char header[384];                  /* the band description the owner asked for */
	unsigned head, tail;
	struct {
		uint8_t kind;              /* 1 = a character, 2 = a special key */
		uint32_t value;
	} key[SG_CON_KEYS];
} con;

static int64_t sg_console(uint32_t owner, int64_t cols, int64_t rows, const char *header)
{
	/* the grid is the console's own; a program that asks for a size gets the screen's */
	(void)cols;
	(void)rows;
	if (con.owned && con.owner != owner)
		return 0;
	con.owned = true;
	con.owner = owner;
	con.head = con.tail = 0;
	con.header[0] = '\0';
	if (header) {
		size_t i = 0;
		for (; header[i] && i < sizeof(con.header) - 1; i++)
			con.header[i] = header[i];
		con.header[i] = '\0';
	}
	if (console_paint)
		console_paint(con.header);       /* band above the grid, both from the console's state */
	else
		console_clear();
	/* The claim is made here, by the call that takes the screen, and not by the launcher: a
	 * program that starts and never asks for a console has not taken anything. */
	kprintf("Console: Cup %u answered gui.console; the screen is a program's\n", owner);
	return 1;
}

static bool sg_console_write(int64_t h, const char *text)
{
	if (!con.owned || h != 1 || !text)
		return false;
	for (const char *p = text; *p; p++)
		console_putc(*p);
	return true;
}

static int64_t sg_console_key(int64_t h, int64_t wait_ms, uint64_t *value)
{
	(void)wait_ms;                 /* never waits: the desktop keeps drawing */
	if (!con.owned || h != 1)
		return -1;
	if (con.head == con.tail)
		return 0;
	uint8_t kind = con.key[con.head].kind;
	if (value)
		*value = con.key[con.head].value;
	con.head = (con.head + 1) % SG_CON_KEYS;
	return (int64_t)kind;
}

static bool sg_console_release(int64_t h)
{
	if (!con.owned || h != 1)
		return false;
	/* Given back by the program itself. The same line is printed when the Cup ends without
	 * asking, in sparkgui_console_drop: a screen is never left claimed by a program that is
	 * gone, failed or not. */
	kprintf("Console: Cup %u gave the screen back; it is the desktop's again\n", con.owner);
	con.owned = false;
	con.owner = 0;
	con.head = con.tail = 0;
	if (conband_hide)
		conband_hide();                  /* the whole screen goes back */
	return true;
}

/* The window manager's side: is a console owned, feed it a key, or take it away from a Cup that
 * has died. A dead program must never keep the screen. */
bool sparkgui_console_owned(void) { return con.owned; }

/* The band description the owner asked for, or an empty string. The desktop draws it. */
const char *sparkgui_console_header(void) { return con.header; }

bool sparkgui_console_key(uint8_t kind, uint32_t value)
{
	if (!con.owned || kind == 0)
		return false;
	unsigned next = (con.tail + 1) % SG_CON_KEYS;
	if (next == con.head)
		return false;                  /* full: a key nobody read is dropped, never queued over */
	con.key[con.tail].kind = kind;
	con.key[con.tail].value = value;
	con.tail = next;
	return true;
}

/*
 * Take the console back whatever the owning program is doing - alive, wedged, or ignoring
 * everything. This is the escape hatch's other half: the person at the machine must always be
 * able to get the screen back from a full-screen program, and the kernel does not ask the
 * program's permission to do it.
 */
void sparkgui_console_force_release(void)
{
	con.owned = false;
	con.owner = 0;
	con.head = con.tail = 0;
	if (conband_hide)
		conband_hide();
}

void sparkgui_console_drop(uint32_t owner)
{
	if (con.owned && con.owner == owner) {
		/* A Cup that ends - exited, faulted or killed - gives the screen back here, whether or
		 * not it ever asked to. A program that is gone must not leave the screen claimed. */
		kprintf("Console: Cup %u ended; the screen is the desktop's again\n", owner);
		con.owned = false;
		con.owner = 0;
		con.head = con.tail = 0;
		if (conband_hide)
			conband_hide();
	}
}

unsigned sparkgui_console_owner(void) { return con.owned ? con.owner : 0; }

static const struct spark_gui_ops ops = {
	sg_open, sg_close, sg_clear, sg_colour, sg_rect, sg_text, sg_event,
	sg_console, sg_console_write, sg_console_key, sg_console_release,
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
