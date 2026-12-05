/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The last step of the pointer's path: a decoded packet becomes a cursor move and a button event
 * in the window manager.
 *
 * It is its own file for one reason. The bug the user found by booting was never in the decoder
 * and never in the window manager: it was in the four lines between them, which no test could
 * reach because they lived inside the desktop's loop. Here the desktop and the end-to-end test
 * call the same function, so a broken wire is a failing test rather than a second boot.
 */
#ifndef GUI_POINTER_H
#define GUI_POINTER_H

#include <emberix/types.h>
#include "mouse.h"

/* Hands the pointer's position and buttons to the window manager if either changed since the
 * last call. True when it did, so the caller knows to redraw. */
bool pointer_apply(struct mouse_state *m);
/* Applies the wheel's motion to the focused window's scrollback. True when it scrolled. */
bool pointer_wheel(struct mouse_state *m);
/* Forgets the last button state, so the next packet is treated as a fresh press. */
void pointer_reset(void);

#endif
