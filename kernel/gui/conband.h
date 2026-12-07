/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The console's header band: the system's chrome, drawn as pixels above the character grid.
 *
 * A text-mode program owns the grid, not the whole screen. The band at the top belongs to the
 * system: the mark, what the machine is, what the program is, and the one instruction that gets a
 * person out of a full-screen program. The program describes the band when it takes the console
 * and never draws it, so it cannot paint over the way out - and the escape is findable by looking
 * at the screen, which on a machine with no serial port is the only place it can be found.
 *
 * Nothing here is a new Spark call: the band is drawn once, at handover, by the kernel.
 */
#ifndef GUI_CONBAND_H
#define GUI_CONBAND_H
#include <emberix/types.h>

/* The band's height in pixels, and the size the mark is drawn at inside it. */
#define CONBAND_H     64
#define CONBAND_MARK  48

/* Reserve the top of the screen and draw the band from the owner's description. The description
 * is a list of "key=value" lines: logo, title, machine, summary, rule. NULL or empty draws the
 * defaults, which is what a program that says nothing gets. */
void conband_show(const char *header);
/* Band and grid together, from the console's own state: the one way the console is painted. */
void console_paint(const char *header);

/* Give the whole screen back to the grid. */
void conband_hide(void);

/* The band's own line about the escape, so a test can check the band carries it. */
const char *conband_escape_hint(void);

#endif
