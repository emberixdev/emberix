/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The apps the desktop runs: the shell, the file manager, the text editor, the image viewer,
 * the settings window, and the dialog box the others raise when something goes wrong.
 *
 * Each app owns one window and keeps its own state, and every app can be driven one key at a
 * time, which is what lets the test suite open a window, type into it and read the result
 * back without a screen or a keyboard.
 */
#ifndef GUI_APPS_H
#define GUI_APPS_H

#include "ember.h"
#include "wm.h"
#include "games.h"
#include "../image/image.h"

enum gui_key {
	GUI_KEY_NONE = 0,
	GUI_KEY_ENTER,
	GUI_KEY_BACKSPACE,
	GUI_KEY_TAB,
	GUI_KEY_UP,
	GUI_KEY_DOWN,
	GUI_KEY_LEFT,
	GUI_KEY_RIGHT,
	GUI_KEY_ESC,
	GUI_KEY_PAGEUP,
	GUI_KEY_PAGEDOWN,
	GUI_KEY_F1, GUI_KEY_F2, GUI_KEY_F3, GUI_KEY_F4, GUI_KEY_F5, GUI_KEY_F6,
	GUI_KEY_F7, GUI_KEY_F8, GUI_KEY_F9, GUI_KEY_F10, GUI_KEY_F11, GUI_KEY_F12,
};

enum app_kind {
	APP_NONE = 0,
	APP_SHELL,
	APP_FILES,
	APP_EDITOR,
	APP_VIEWER,
	APP_SETTINGS,
	APP_INFO,
	APP_DIALOG,
	APP_GAME,
	APP_CINDER,
	APP_GL,
	APP_VK,
};

#define APP_MAX 8
#define EDIT_MAX_LINES 40
#define EDIT_COLS 78
#define IMG_POOL_W 192
#define IMG_POOL_H 144

struct app {
	enum app_kind kind;
	int win;                        /* the window id, or 0 */
	int node;                       /* the file this app works on */
	int dir;                        /* the directory the file manager lists */
	unsigned sel;                   /* the selected row */
	unsigned top;                   /* the first row shown */
	char path[96];
	bool dirty;
	unsigned cursor;                /* the line the editor is on */
	char text[EDIT_MAX_LINES][EDIT_COLS + 1];
	unsigned nlines;
	unsigned steps;                 /* APP_CINDER: the steps the machine ran */
	const char *error;              /* APP_CINDER: the sentence the machine stopped with */
	struct game game;               /* APP_GAME: Minesweeper, Snake or Lights Out */
	struct ember_ctx ember;         /* APP_CINDER: the Ember API's state for a graphical app */
	unsigned gl_angle;              /* APP_GL: degrees the cube is turned */
	unsigned vk_angle;              /* APP_VK: degrees the cube is turned */
	bool vk_paused;                 /* APP_VK */
	bool gl_paused;                 /* APP_GL */
	bool graphic;                   /* APP_CINDER: the program draws; it is run per frame */
	int pending_key;                /* APP_CINDER graphic: the key for the next run */
	int pending_cx, pending_cy;     /* APP_CINDER graphic: the click for the next run */
};

void apps_init(void);
unsigned apps_count(void);
struct app *apps_at(unsigned i);
struct app *apps_find_window(int win);
struct app *apps_open(enum app_kind kind);
void apps_window_closed(int win);
/* Give an app back when its window could not be opened. */
void apps_discard(struct app *a);

struct app *app_open_files(int dir);
struct app *app_open_editor(int node);
struct app *app_open_viewer(int node);
struct app *app_open_settings(void);
/* Which Windows version row the settings panel has selected. The panel draws no text lines, so
 * this is what a caller (and the test suite) reads instead of the window's contents. */
unsigned settings_version_index(void);
struct app *app_open_game(enum game_kind kind);
struct app *app_open_info(const char *title, const char *text);
struct app *app_open_about(void);
/* A compiled Cinder app from the tree, run in its own window (kernel/gui/cinderapp.c). */
struct app *app_open_cinder(int node);
struct app *app_dialog(const char *title, const char *text);
/* Open whatever a path is: a folder, a text file, an image, a program or a library. */
struct app *app_open_path(int node);

void app_redraw(struct app *a);
bool app_key(struct app *a, char c);
bool app_special(struct app *a, enum gui_key k);

/* The one decode target the viewer uses (the decoders are not reentrant). */
struct image *app_image_pool(void);

#endif
