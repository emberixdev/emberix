/* SPDX-License-Identifier: Apache-2.0 */
/*
 * What one key event does, once the keyboard has decoded it.
 *
 * The rules used to live inside desktop_key(), next to the hardware, and that is exactly why a
 * tested decoder did not prove the desktop was wired up: Space decoded correctly and was then
 * dropped here. They live on their own now, with no hardware in them, so the whole path from
 * scancode to the character a window receives can be driven in the host test suite.
 */
#ifndef GUI_KEYROUTE_H
#define GUI_KEYROUTE_H

#include <emberix/types.h>
#include "kbd.h"

/* One decoded key: focus the window it belongs to, switch windows, open the Start menu, or hand
 * the key to the focused app. */
void keyroute_dispatch(struct kbd_event ev);

#endif
