/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The Start menu: the list of what the desktop can open, from the Start button or the Windows
 * key. See startmenu.c.
 */
#ifndef GUI_STARTMENU_H
#define GUI_STARTMENU_H

#include <emberix/types.h>
#include "apps.h"

void startmenu_open(void);      /* opens it, or closes it when it is already open */
void startmenu_close(void);
bool startmenu_active(void);
int startmenu_window(void);     /* the menu's window id, or 0 */
/* A key in the menu. True when the menu used it. */
bool startmenu_key(enum gui_key k);
/* A click inside the menu's content, in content coordinates. */
void startmenu_click(int cx, int cy);
/* The rows the menu was built with: the system items, then one row per compiled app in /Apps.
 * These let a test read the menu and run a row without a screen or a pointer. */
unsigned startmenu_rows(void);
const char *startmenu_row_label(unsigned i);
int startmenu_row_app(unsigned i);
bool startmenu_run_row(unsigned i);

/* The right-click menu: new shell, next theme, refresh, properties. */
void contextmenu_open(int x, int y);
/* The bar's own right-click menu, which opens away from the edge the bar is on. */
void contextmenu_open_taskbar(int x, int y);
void contextmenu_close(void);
bool contextmenu_active(void);
int contextmenu_window(void);
/* A key in the context menu. True when it used it. */
bool contextmenu_key(enum gui_key k);

#endif
