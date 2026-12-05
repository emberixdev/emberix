/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Controls: the widgets a window draws inside itself, in the style of Windows XP's Luna.
 *
 * The window manager owns the frame, the title bar, the caption buttons and the taskbar; the
 * things a program puts inside its client area are here. They are plain drawing functions plus
 * the measurements a caller needs to place them and to hit-test a click, so a program can draw
 * a button and then ask where that button was without keeping a second copy of the geometry.
 *
 * Every function clips to the surface's clip rectangle, and every one of them measures its text
 * with the font before it draws, so a label that does not fit is cut at a character boundary
 * instead of running out of its control.
 */
#ifndef GUI_CONTROLS_H
#define GUI_CONTROLS_H

#include "surface.h"

/* How a button is drawn. A caller passes the state it wants; there is no hidden state here. */
#define UI_BTN_NORMAL   0
#define UI_BTN_HOVER    1
#define UI_BTN_PRESSED  2
#define UI_BTN_DISABLED 3

/* The row height the controls share, so a column of them lines up. */
#define UI_ROW_H 22

/* A push button: a rounded gradient face, a 1 px border, a gloss on the top half and a pressed
 * state that sinks the face and moves the label. Width and height are the caller's; these two
 * helpers give the natural size for a label so a dialog can lay itself out. */
void ui_button(struct surface *s, int x, int y, int w, int h, const char *label, unsigned state);
int ui_button_width(const char *label);
int ui_button_height(void);

/* A single-line text field: a sunken white box with a 1 px dark edge. `caret` is the character
 * index the cursor sits at (-1 for none) and is drawn only when `focused`. Text longer than the
 * box is shown from its tail, so the caret is always visible. */
void ui_textfield(struct surface *s, int x, int y, int w, int h, const char *text, size_t len,
		  int caret, bool focused);
int ui_textfield_height(void);

/* A check box and a radio button, with their label. The box is 13x13 and the label starts 19 px
 * in; ui_check_width is the width of the box plus the label, for layout. */
void ui_checkbox(struct surface *s, int x, int y, const char *label, bool checked, bool hover);
void ui_radio(struct surface *s, int x, int y, const char *label, bool checked, bool hover);
int ui_check_width(const char *label);

/* A group box: a 1 px rounded frame with its title written into the top-left of the border. */
void ui_groupbox(struct surface *s, int x, int y, int w, int h, const char *title,
		 uint32_t bg);

/* A menu bar: the row of words across the top of a window. `open` is the index of the menu whose
 * dropdown is showing, or -1. ui_menubar_item_rect answers where item `i` was drawn, which is
 * what a click and the dropdown's x position both need. */
int ui_menubar_height(void);
void ui_menubar(struct surface *s, int x, int y, int w, const char *const *items, int n,
		int open);
bool ui_menubar_item_rect(int x, int h, const char *const *items, int n, int i, int *bx,
			  int *bw);

/* A dropdown: the panel under an open menu. An item of NULL or "-" is a separator. `hover` is
 * the highlighted row (-1 for none). Returns the panel's height, so the caller can place it. */
int ui_menu(struct surface *s, int x, int y, int w, const char *const *items, int n, int hover);
int ui_menu_width(const char *const *items, int n);

/* A title in the window's own text, for a dialog that needs a heading above its controls. */
void ui_heading(struct surface *s, int x, int y, const char *text);
int ui_heading_height(void);

#endif
