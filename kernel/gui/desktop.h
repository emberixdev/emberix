/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Hearth, the Emberix desktop.
 *
 * The desktop is the last thing the kernel brings up: it decodes the wallpaper and the icons
 * through the image library, builds the window manager on the real framebuffer, starts the
 * shell, and then runs one loop that reads the keyboard, hands each key to whichever window
 * has the focus, and redraws. F10 leaves it and puts the text console back.
 *
 * Style, recorded as a decision: Windows XP's layout (a start button with its picture in the
 * top bar, a bar of window buttons, a clock, a light window body in the Luna theme) with
 * Haiku's restraint about what the desktop actually does. The apps are Cinder-facing system
 * apps written in C for now; the heavy drawing and decoding live in the shared runtime.
 */
#ifndef GUI_DESKTOP_H
#define GUI_DESKTOP_H

#include <emberix/types.h>
#include "kbd.h"
#include "surface.h"

/* Decode the wallpaper and icons, build the window manager, open the shell. */
bool desktop_start(void);
/* The loop: poll the keyboard, dispatch, render. Returns when the user presses F10. */
void desktop_run(void);
/* One key event, as the loop would deliver it. Exposed so the layer can be driven in tests. */
void desktop_key(struct kbd_event ev);
void desktop_render(void);
void desktop_clock(void);
bool desktop_active(void);
/* The pointer's speed, 1..10 (5 is the default, 6 what the desktop starts at). */
void desktop_mouse_speed(unsigned speed);
unsigned desktop_mouse_speed_get(void);
/* Which pointer is in use, and switching it: absolute when the machine offers a VMware
 * backdoor, PS/2 relative otherwise. False when the switch was refused. */
bool desktop_pointer_absolute(void);
bool desktop_pointer_mode(bool want_absolute);
/* The screen the desktop draws into, for a test to read back. */
struct surface *desktop_surface(void);

#endif
