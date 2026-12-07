/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The theme table: five themes, picked by index or by name. Luna is the default - the
 * Windows XP look the desktop is styled after - and the other two keep their own palettes
 * through the same fields, so switching themes is still only a data change.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/gui/theme.h"
#include "harness.h"

int main(void)
{
	theme_init();
	CHECK(theme_count() == 5);
	CHECK(theme_current_index() == 0);
	CHECK_STR(theme_current()->name, "Luna");

	/* Luna's palette: XP's blue taskbar and title bars, the green start button, the
	 * light window body */
	const struct gui_theme *luna = theme_at(0);
	/* the bar's gradient is the target desktop's, measured off it: (80,141,186) at the lit top
	 * edge down to (20,66,99) at the bottom */
	CHECK(luna->taskbar_top == 0x508DBAu && luna->taskbar_bottom == 0x144263u);
	CHECK(luna->title_focus_top == 0x3C81F3u && luna->title_focus_bottom == 0x0055D4u);
	CHECK(luna->start_hi == 0x67A64Bu && luna->start_lo == 0x2C6A1Eu);
	CHECK(luna->window_bg == 0xECE9D8u);
	CHECK(luna->tray == 0x1290E8u);

	/* Ember and Graphite keep their identities through the same fields */
	CHECK_STR(theme_at(1)->name, "Ember");
	CHECK(theme_at(1)->accent == 0xE06C2Cu);
	CHECK(theme_at(1)->window_bg == 0x181E24u);
	CHECK_STR(theme_at(2)->name, "Graphite");
	CHECK(theme_at(2)->accent == 0x9AA4B0u);
	CHECK_STR(theme_at(3)->name, "Slate");
	CHECK(theme_at(3)->accent == 0x3FB8A6u);
	CHECK(theme_at(3)->window_bg == 0x14191Eu);
	CHECK_STR(theme_at(4)->name, "Paper");
	CHECK(theme_at(4)->accent == 0x2F6FBFu);
	CHECK(theme_at(4)->window_bg == 0xF7F5F0u);

	/* every theme is named, described, and stays readable: text stands off its ground */
	for (unsigned i = 0; i < theme_count(); i++) {
		const struct gui_theme *t = theme_at(i);
		CHECK(t->name && t->name[0]);
		CHECK(t->note && t->note[0]);
		CHECK(t->window_text != t->window_bg);
		CHECK(t->deck_text != t->taskbar_top && t->deck_text != t->taskbar_bottom);
		CHECK(t->button_text != t->button_hi && t->button_text != t->button_lo);
		CHECK(t->start_text != t->start_hi && t->start_text != t->start_lo);
		CHECK(t->title_text != t->title_focus_top && t->title_text != t->title_focus_bottom);
		/* gradients actually grade: the two ends of each bar differ */
		CHECK(t->taskbar_top != t->taskbar_bottom);
		CHECK(t->title_focus_top != t->title_focus_bottom);
		CHECK(t->title_top != t->title_bottom);
		CHECK(t->button_hi != t->button_lo);
		CHECK(t->start_hi != t->start_lo);
	}

	/* selection, by index and by name, in any case */
	CHECK(theme_select(1));
	CHECK(theme_current_index() == 1);
	CHECK_STR(theme_current()->name, "Ember");
	CHECK(theme_select_name("graphite"));
	CHECK(theme_current_index() == 2);
	CHECK(theme_select_name("paper"));
	CHECK(theme_current_index() == 4);
	CHECK(theme_select_name("SLATE"));
	CHECK(theme_current_index() == 3);
	CHECK(theme_select(2));
	CHECK(theme_select_name("GRAPHITE"));
	CHECK(theme_current_index() == 2);
	CHECK(theme_select_name("Luna"));
	CHECK(theme_current_index() == 0);
	/* a name that is not a theme changes nothing */
	CHECK(!theme_select_name("plaid"));
	CHECK(theme_current_index() == 0);
	CHECK(!theme_select_name(""));
	CHECK(!theme_select_name(NULL));
	/* an index out of range is refused, and the theme stays */
	CHECK(!theme_select(5));
	CHECK(theme_current_index() == 0);
	/* theme_at clamps rather than reading past the table */
	CHECK(theme_at(99) == theme_at(0));

	/* every name, for a help line */
	for (unsigned i = 0; i < theme_count(); i++)
		CHECK(strstr(theme_names(), theme_at(i)->name) != NULL);

	TEST_DONE();
}
