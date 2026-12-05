/* SPDX-License-Identifier: Apache-2.0 */
/* The GUI's side of the Spark gui.* calls: see sparkgui.c. */
#ifndef GUI_SPARKGUI_H
#define GUI_SPARKGUI_H

#include <emberix/types.h>

/* Give the Spark dispatch its window manager. Called once, from the desktop's start-up. */
void sparkgui_install(void);
/* How many windows the apps own right now: the Start menu and the tests use it. */
unsigned sparkgui_open_windows(void);

#endif
