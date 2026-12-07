/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The start menu's settings and entries. See menuconf.h for where the numbers come from.
 *
 * Nothing here draws anything. This file is the one place a number or a row is written down, so
 * that the drawing code, the click arithmetic and (later) the registry all agree on what the menu
 * is without any of them holding a copy.
 */
#include <kernel.h>
#include "menuconf.h"

/* The measured geometry, in pixels at 800x600, where one unit is one pixel. */
const struct menu_text menu_texts[] = {
	{"menu.header.name", "USER"},
};
const unsigned menu_text_count = sizeof(menu_texts) / sizeof(menu_texts[0]);

const char *menu_text(const char *name, const char *fallback)
{
	for (unsigned i = 0; i < menu_text_count; i++)
		if (!strcmp(menu_texts[i].name, name))
			return menu_texts[i].value;
	return fallback;
}

const struct menu_setting menu_settings[] = {
	{ "menu.width", 380 },          /* the whole menu, flush with the screen's left edge */
	{ "menu.pane.split", 190 },     /* the left pane's width; the right pane gets the rest */
	{ "menu.header.height", 60 },
	{ "menu.footer.height", 41 },
	{ "menu.icon", 24 },            /* both panes */
	{ "menu.item.height", 32 },     /* a one-line item in the right pane */
	{ "menu.item.left.height", 40 },/* a one-line item in the left pane */
	{ "menu.item.two_line", 50 },   /* a title with a grey line under it */
	{ "menu.separator", 8 },        /* the gap a separator line takes */
	{ "menu.pad", 8 },              /* the inset from a pane's edge to its icons */
	{ "menu.header.picture", 48 },
	{ "menu.pane.top", 10 },        /* from the header's bottom edge to the first icon */  /* the picture at the left of the header */
	/* the pane height, measured off the capture: the left rows do not fill it, and the
	 * All Programs row sits on its floor */
	{"menu.pane.height", 371},
};
const unsigned menu_setting_count = sizeof(menu_settings) / sizeof(menu_settings[0]);

int menu_setting(const char *name, int fallback)
{
	if (!name)
		return fallback;
	for (unsigned i = 0; i < menu_setting_count; i++)
		if (!strcmp(menu_settings[i].name, name))
			return menu_settings[i].value;
	return fallback;
}

/* Our own things, in XP's slots and nobody else's: the reference's product names are not here,
 * and a slot we have nothing for is left out rather than filled with something invented. */
const struct menu_entry menu_entries[] = {
	/* the left pane: our programs, most used first, then All Programs at the bottom */
	{ "Hearth Shell", "the command line", ICON_MARK, MENU_SHELL, MENU_E_LEFT | MENU_E_TWOLINE },
	{ "Minesweeper", NULL, ICON_PROGRAM, MENU_MINES, MENU_E_LEFT },
	{ "Snake", NULL, ICON_PROGRAM, MENU_SNAKE, MENU_E_LEFT },
	{ "Lights Out", NULL, ICON_PROGRAM, MENU_LIGHTS, MENU_E_LEFT },
	{ "All Programs", NULL, ICON_PROGRAM, MENU_ALLPROGRAMS,
	  MENU_E_LEFT | MENU_E_BOLD | MENU_E_ARROW },

	/* the right pane: the places, where XP keeps My Documents, Control Panel and Help */
	{ "Files", NULL, ICON_FOLDER, MENU_FILES, 0 },
	{ "Settings", NULL, ICON_PROGRAM, MENU_SETTINGS, MENU_E_SEP_AFTER },
	{ "About Emberix", NULL, ICON_LIBRARY, MENU_ABOUT, MENU_E_SEP_AFTER },
	{ "Run...", NULL, ICON_PROGRAM, MENU_SHELL, 0 },

};
const unsigned menu_entry_count = sizeof(menu_entries) / sizeof(menu_entries[0]);
