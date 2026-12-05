/* SPDX-License-Identifier: Apache-2.0 */
/* The shell: a window, a prompt, and the commands that open the rest of the desktop. */
#ifndef GUI_SHELL_H
#define GUI_SHELL_H

#include "apps.h"

void shell_start(void);
struct app *shell_app(void);
/* One character, or one special key, from whoever has the focus. */
void shell_key(char c);
void shell_special(enum gui_key k);
/* Ctrl with a letter, in the shell: Ctrl+C clears the line, Ctrl+L clears the window. */
void shell_ctrl(char c);
/* Run one line as if it had been typed. */
void shell_exec(const char *line);
/* Where the shell prints its output (the window id), for the desktop's status line. */
int shell_window(void);

#endif
