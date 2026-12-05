/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Ember API: what a Cinder program can do on the desktop, shared by games and apps.
 *
 * A program is run once per event (a key, a click, or a repaint) from the top. It draws the whole
 * picture each time with rect/frame/line/text, reads the event with key()/clickx()/clicky(), and
 * keeps what must survive between runs in 256 numbered slots with get(i)/set(i, v), because the
 * machine itself is reloaded for every run. Slot 0 is 0 on the first run, so a program starts with
 * `if get(0) == 0 then ... init ... set(0, 1) end`.
 *
 *   rgb(r,g,b)          colour number          clear(c)             fill the whole canvas
 *   rect(x,y,w,h,c)     filled rectangle       frame(x,y,w,h,c)     one-pixel outline
 *   line(x0,y0,x1,y1,c) straight or diagonal   text(x,y,s,c)        string at (x,y), 8x16 font
 *   key()               0 when no key; 1 up, 2 down, 3 left, 4 right, 10 enter, else ASCII
 *   clickx(), clicky()  -1 when no click, else the pixel in canvas coordinates
 *   time()              milliseconds on the ember clock (a frame counter at 16 ms a run on the host)
 *   get(i), set(i,v)    persistent slots 0..255        width(), height()  canvas size
 *
 * Without a surface (ctx.s NULL) every drawing call is counted and ignored: that is how the
 * desktop tells a graphical program from a text one, and how a test runs a program headless.
 */
#ifndef GUI_EMBER_H
#define GUI_EMBER_H

#include "surface.h"
#include "../cinder/cinder.h"

#define EMBER_SLOTS 256

enum ember_key { EK_NONE = 0, EK_UP = 1, EK_DOWN = 2, EK_LEFT = 3, EK_RIGHT = 4, EK_ENTER = 10 };

struct ember_ctx {
	struct surface *s;        /* the canvas, or NULL for a headless run */
	int x, y, w, h;           /* the canvas rectangle on that surface */
	int key;                  /* the event for this run */
	int clickx, clicky;       /* -1 when no click */
	int64_t slot[EMBER_SLOTS];
	uint64_t clock_ms;        /* advances 16 per run */
	unsigned draw_calls;      /* drawing builtins called, over the context's life */
	unsigned runs;
};

void ember_init(struct ember_ctx *e);
/* Load and run a compiled program once with this context. False + ci->error on a stop. */
bool ember_run(struct cinder *ci, struct ember_ctx *e, const uint8_t *bytes, size_t len);
/* The same machine setup without running, for callers that stage their own output sink. */
void ember_install(struct cinder *ci, struct ember_ctx *e);

#endif
