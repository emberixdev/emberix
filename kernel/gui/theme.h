/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Themes: every colour the desktop uses, in one table.
 *
 * The window manager, the taskbar and the apps ask the theme for their colours instead of
 * naming them, so a theme is a data change and nothing else. Three ship: Luna (the default,
 * Windows XP's blue and green, light windows), Ember (dark, with the orange accent) and
 * Graphite (neutral, for long reading), Slate (a dark terminal, one teal accent) and Paper (light
 * and warm, one blue accent). A theme can be
 * switched from the shell (`theme ember`)
 * or from the settings window, and the choice applies to the next frame.
 *
 * Bars and buttons are vertical gradients, so most colours come in pairs: the top edge and
 * the bottom edge. Solid pieces name one colour.
 */
#ifndef GUI_THEME_H
#define GUI_THEME_H

#include <emberix/types.h>

#define THEME_COUNT 5
#define THEME_NAME_MAX 16

struct gui_theme {
	const char *name;
	const char *note;
	uint32_t desktop;          /* behind the windows, when there is no wallpaper */
	uint32_t taskbar_top;      /* the taskbar's gradient, top edge */
	uint32_t taskbar_bottom;   /* ... and bottom edge */
	uint32_t deck_text;        /* text on the taskbar */
	uint32_t accent;           /* the caret, the focused window's border */
	uint32_t accent_text;      /* text on the accent colour */
	uint32_t window_bg;
	uint32_t window_text;
	uint32_t frame;            /* an unfocused window's border */
	uint32_t frame_focus;      /* the focused window's border: XP's blue, not the accent */
	uint32_t title_top;        /* an unfocused title bar, top edge */
	uint32_t title_bottom;     /* ... and bottom edge */
	uint32_t title_focus_top;  /* the focused title bar, top edge */
	uint32_t title_focus_bottom;
	uint32_t title_text;
	uint32_t button_hi;        /* task and dialog buttons, top edge */
	uint32_t button_lo;        /* ... and bottom edge */
	uint32_t button_text;
	uint32_t start_hi;         /* the start button's green gradient, top edge */
	uint32_t start_lo;
	uint32_t start_text;
	uint32_t tray;             /* the recessed clock tray */

	/* A bar painted scanline by scanline from a measured ramp, when a theme carries one: the
	 * rows run top to bottom and are stretched over the bar's height. NULL falls back to the
	 * taskbar_top/taskbar_bottom pair, which is what the other themes use. The tray has its own
	 * ramp because the target's tray falls away faster than the bar it sits in. */
	const uint32_t *bar_ramp;
	unsigned bar_ramp_n;
	const uint32_t *tray_ramp;
	unsigned tray_ramp_n;
	uint32_t dialog_frame;     /* a dialog's border */

	/* A menu: its panel, its border, its text, the bar the pointer is on, and its shadow. These
	 * are separate from the accent on purpose - the accent is the theme's own brand colour, and a
	 * menu painted in it reads as one highlighted line rather than a menu. A theme that leaves
	 * them zero gets its window colours and its accent, which is what every theme did before. */
	uint32_t menu_bg, menu_border, menu_text;
	uint32_t menu_sel_top, menu_sel_bottom, menu_sel_text;
	uint32_t menu_shadow;

	/* A title bar painted scanline by scanline from a measured ramp, when a theme carries one:
	 * rows top to bottom, stretched over the bar. NULL falls back to the title_top/title_bottom
	 * pair. The focused and the unfocused bar carry their own ramp: the contrast between them is
	 * most of what makes a window look focused. */
	const uint32_t *title_ramp;
	unsigned title_ramp_n;
	const uint32_t *title_ramp_off;
	unsigned title_ramp_off_n;
};

void theme_init(void);
unsigned theme_count(void);
const struct gui_theme *theme_at(unsigned i);
const struct gui_theme *theme_current(void);
unsigned theme_current_index(void);
bool theme_select(unsigned index);
/* "luna", "Luna", "ember", "graphite": the name, case-folded. */
bool theme_select_name(const char *name);
/* Every name, comma separated, for a help line. */
const char *theme_names(void);

#endif
