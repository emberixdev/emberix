/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A Cinder app from the tree, running in its own window.
 *
 * The window shows what the app printed through say(), a line at a time; Enter or F5 runs it
 * again, and the arrows scroll. When the machine stops the app, the sentence it stopped with is
 * printed on the next line, after the output that led to it: a failure that hides the app's own
 * output is a failure nobody can debug. See kernel/gui/cinderapp.c.
 */
#ifndef GUI_CINDERAPP_H
#define GUI_CINDERAPP_H

#include "apps.h"

/* Open /Apps/<file>.cin (or any node holding a compiled app) in a window and run it. */
struct app *app_open_cinder(int node);
void cinderapp_redraw(struct app *a);
/* Enter, F5 and the scroll keys. True when the app used the key. */
bool cinderapp_special(struct app *a, enum gui_key k);

#endif
