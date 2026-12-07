/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The start menu's numbers and its list, in one place.
 *
 * Every pixel the menu is drawn with is a named setting here, and every item it holds is an entry
 * in one list. The drawing code and the click arithmetic both read these, so a click lands where
 * the thing is drawn, and there is no second copy of a number anywhere.
 *
 * This is the shape the registry will hold: named settings with values, plus a list of entries.
 * Pointing it at the registry later is a change of source, not of code - the defaults below become
 * the values that are there when nothing has been written yet.
 *
 * The numbers are measured off a real Windows XP Luna start menu, 1:1 at 800x600 (the capture is
 * named in docs/plans/0.6.0-worklog.md): menu 380 wide with the panes split at 190, a 60 px
 * header, a 41 px footer, 24 px icons in both panes, 32 px for a one-line item in the right pane,
 * 40 px for one in the left and 50 px for a two-line one.
 */
#ifndef GUI_MENUCONF_H
#define GUI_MENUCONF_H

#include "icons.h"

/* What a row does when it is run. */
enum menu_action {
	MENU_SHELL = 0,
	MENU_FILES,
	MENU_SETTINGS,
	MENU_MINES,
	MENU_SNAKE,
	MENU_LIGHTS,
	MENU_ABOUT,
	MENU_CLOSE,
	MENU_APP,          /* a program in /Apps, chosen by its node */
	MENU_LOGON,        /* back to the profile chooser */
	MENU_ALLPROGRAMS,  /* the left pane switches to the full program list */
};

/* Where an entry lives and how it is drawn. */
enum menu_flags {
	MENU_E_LEFT = 1u << 0,      /* the white pane, otherwise the light blue one */
	MENU_E_FOOTER = 1u << 1,    /* the band along the bottom */
	MENU_E_TWOLINE = 1u << 2,   /* a title with a grey line under it */
	MENU_E_BOLD = 1u << 3,      /* All Programs is the bold one */
	MENU_E_ARROW = 1u << 4,     /* and it carries the green arrow */
	MENU_E_SEP_AFTER = 1u << 5, /* a 1 px line under this entry */
	MENU_E_APPS = 1u << 6,      /* one of the tree's programs: shown when All Programs is on */
};

struct menu_entry {
	const char *label;
	const char *sub;            /* the grey second line, or NULL */
	enum gui_icon icon;
	enum menu_action action;
	unsigned flags;
};

struct menu_setting {
	const char *name;
	int value;
};

extern const struct menu_setting menu_settings[];
extern const unsigned menu_setting_count;
extern const struct menu_entry menu_entries[];
extern const unsigned menu_entry_count;

/* One named setting, or `fallback` when the name is not there. */
/* Text settings: the same shape, for values that are words rather than numbers. */
struct menu_text { const char *name; const char *value; };
extern const struct menu_text menu_texts[];
extern const unsigned menu_text_count;
const char *menu_text(const char *name, const char *fallback);

int menu_setting(const char *name, int fallback);

#endif
