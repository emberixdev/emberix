/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The logon screen: a chooser, not a lock. It lists the profiles, lets a person pick one, and says
 * in its own text that it protects nothing. Returns the index chosen, or -1 when there is no
 * framebuffer to draw on.
 */
#ifndef GUI_LOGON_H
#define GUI_LOGON_H

int logon_run(void);

#endif
