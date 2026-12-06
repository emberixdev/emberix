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

/* The console, for the keyboard and for the window manager: whether one is owned, who owns it,
 * a key to hand it, and taking it away from a Cup that has died. */
bool sparkgui_console_owned(void);
unsigned sparkgui_console_owner(void);
bool sparkgui_console_key(uint8_t kind, uint32_t value);
void sparkgui_console_drop(uint32_t owner);
/* Take the console back from whoever owns it, without asking. */
void sparkgui_console_force_release(void);
/* The band description the console's owner asked for, or an empty string. */
const char *sparkgui_console_header(void);
