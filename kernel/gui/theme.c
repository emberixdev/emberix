/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "theme.h"
#include "surface.h"
#include "../core/profile.h"

/* Luna is the default: it is the Windows XP look the desktop is styled after. The other two
 * keep their own palettes through the same fields, so a theme switch is still only data. */
static const uint32_t luna_bar_ramp[] = {
	0x104372u, 0x69A2CFu, 0x5190BBu, 0x4D8CB8u, 0x538DBBu, 0x4E8CBBu, 0x4886B5u, 0x4A88B7u,
	0x4684B3u, 0x4583B2u, 0x3E7CABu, 0x417FAEu, 0x3E7CABu, 0x3878A8u, 0x3474A4u, 0x205E8Fu,
	0x215F90u, 0x1F5B8Du, 0x1D598Bu, 0x1E588Au, 0x1E588Au, 0x1D5382u, 0x184E7Du, 0x1B4F7Fu,
	0x174A79u, 0x184974u, 0x15456Du, 0x194769u, 0x144263u,
};
static const uint32_t luna_tray_ramp[] = {
	0x00264Fu, 0x477DA9u, 0x2C6A9Bu, 0x286498u, 0x226997u, 0x235F95u, 0x1C5B8Eu, 0x206294u,
	0x21649Bu, 0x195E99u, 0x15588Fu, 0x1D608Bu, 0x185A7Au, 0x245381u, 0x24517Bu, 0x1E496Bu,
	0x264E68u, 0x0E344Bu, 0x11354Du, 0x032741u, 0x052844u, 0x09253Du, 0x09273Fu, 0x06253Au,
	0x0A293Du, 0x052234u, 0x082233u, 0x04192Cu, 0x06192Au,
};

/* The focused title bar, measured column by column off a native 800x600 Windows XP Pro capture
 * (guidebookgallery, desktop with applications): the bar is 30 rows there and every row is here.
 * A bright lip at the top, a deep blue body that dips, then lifts to a lighter bottom edge and a
 * dark last row. This is not two colours, which is why it is a ramp. */
static const uint32_t luna_title_ramp[] = {
	0x0058EEu, 0x3F97FFu, 0x2B90FFu, 0x0372FFu, 0x0365F1u, 0x005CE9u, 0x0058E6u, 0x0054E3u,
	0x0054E3u, 0x0054E3u, 0x0055E5u, 0x0055E5u, 0x0055E5u, 0x0055E5u, 0x0055EAu, 0x0058EEu,
	0x005BF2u, 0x005AF5u, 0x0060F9u, 0x0164F9u, 0x026AFEu, 0x026AFEu, 0x026AFEu, 0x026AFEu,
	0x0065FDu, 0x0060FCu, 0x004DE3u, 0x0043CFu,
};

/* The unfocused bar from the same capture, off two different windows, which agree row for row: a
 * pale blue-grey, no lip worth the name, and it never reaches the focused bar's saturation. */
static const uint32_t luna_title_ramp_off[] = {
	0x688DE0u, 0x98B2E8u, 0x9DB9EBu, 0x8AACE7u, 0x7EA2E4u, 0x7B9DE1u, 0x7A99E0u, 0x7996DEu,
	0x7996DEu, 0x7996DEu, 0x7A96DFu, 0x7A96DFu, 0x7A96DFu, 0x7B97E0u, 0x7B99E1u, 0x7B99E1u,
	0x7D9BE3u, 0x7D9BE3u, 0x7F9FEAu, 0x7FA2EAu, 0x80A5EBu, 0x81A7ECu, 0x82A9E9u, 0x82A9E9u,
	0x81A7E8u, 0x80A5E7u, 0x7E9DE5u, 0x7A93DFu,
};

static const struct gui_theme themes[THEME_COUNT] = {
	{
		.name = "Luna",
		.note = "Windows XP's blue and green, light windows",
		.desktop = 0x4A6FA5u,
		/* measured off the target desktop, not guessed: the band runs from (80,141,186) at
		 * its lit top edge to (20,66,99) at the bottom */
		.taskbar_top = 0x508DBAu, .taskbar_bottom = 0x144263u, .deck_text = 0xFFFFFFu,
		.accent = 0xE88A18u, .accent_text = 0x14181Cu,
		.window_bg = 0xECE9D8u, .window_text = 0x14181Cu,
		/* the frame, measured on the same capture: an unfocused window's edge is the pale blue
		 * at the top of its own title ramp, and a focused one's is the dark blue that sits
		 * above the bar (8,49,217), not the accent colour */
		.frame = 0x688DE0u, .frame_focus = 0x0831D9u,
		.title_top = 0x9DB9EBu, .title_bottom = 0x7A96C8u,
		.title_focus_top = 0x3C81F3u, .title_focus_bottom = 0x0055D4u,
		.title_ramp = luna_title_ramp, .title_ramp_n = 28,
		.title_ramp_off = luna_title_ramp_off, .title_ramp_off_n = 28,
		.title_text = 0xFFFFFFu,
		.button_hi = 0xF4F2EAu, .button_lo = 0xD8D2C0u, .button_text = 0x14181Cu,
		.start_hi = 0x67A64Bu, .start_lo = 0x2C6A1Eu, .start_text = 0xFFFFFFu,
		.tray = 0x1290E8u,
		/* The bar and the tray, measured scanline by scanline off the target desktop (799x600,
		 * y 571..599): the bar's lit line is its second row, then a slow fall to a hard step at
		 * row 15, then the lower band. The tray keeps the lit line and falls away faster. */
		.bar_ramp = luna_bar_ramp, .bar_ramp_n = sizeof luna_bar_ramp / sizeof luna_bar_ramp[0],
		.tray_ramp = luna_tray_ramp,
		.tray_ramp_n = sizeof luna_tray_ramp / sizeof luna_tray_ramp[0],
		.dialog_frame = 0xC8A020u,
		/* The menu: a white panel with a one pixel #A6A6A6 border, measured off an XP context
		 * menu capture at 1:1. The selection is the same blue as the focused title bar, also
		 * measured off the target - XP's menu does not use the theme's accent for it, and ours
		 * was, which is why the highlight was Ember orange on a Luna desktop. */
		.menu_bg = 0xFFFFFFu, .menu_border = 0xA6A6A6u, .menu_text = 0x14181Cu,
		.menu_sel_top = 0x3C81F3u, .menu_sel_bottom = 0x0055D4u, .menu_sel_text = 0xFFFFFFu,
		.menu_shadow = 0x6E6E6Eu,
	},
	{
		.name = "Ember",
		.note = "dark, with Ember's orange accent",
		.desktop = 0x101418u,
		.taskbar_top = 0x242C34u, .taskbar_bottom = 0x171C22u, .deck_text = 0xC8D0D8u,
		.accent = 0xE06C2Cu, .accent_text = 0x14181Cu,
		.window_bg = 0x181E24u, .window_text = 0xD8E0E8u,
		.frame = 0x3A444Eu, .frame_focus = 0xC2601Eu,
		.title_top = 0x2C353Fu, .title_bottom = 0x21272Eu,
		.title_focus_top = 0xA64A18u, .title_focus_bottom = 0x7C3410u,
		.title_text = 0xFFE8D8u,
		.button_hi = 0x2E3841u, .button_lo = 0x1F262Du, .button_text = 0xC8D0D8u,
		.start_hi = 0xF07C36u, .start_lo = 0xB34E16u, .start_text = 0x14181Cu,
		.tray = 0x12171Cu,
		.dialog_frame = 0x401C14u,
	},
	{
		.name = "Graphite",
		.note = "neutral greys, quiet",
		.desktop = 0x22252Au,
		.taskbar_top = 0x383D44u, .taskbar_bottom = 0x262A2Fu, .deck_text = 0xD0D4DAu,
		.accent = 0x9AA4B0u, .accent_text = 0x181A1Eu,
		.window_bg = 0x262A2Fu, .window_text = 0xDCE0E6u,
		.frame = 0x4A5058u, .frame_focus = 0x8A94A0u,
		.title_top = 0x3A4048u, .title_bottom = 0x2E3339u,
		.title_focus_top = 0x6B7580u, .title_focus_bottom = 0x4E565Fu,
		.title_text = 0xF0F2F5u,
		.button_hi = 0x434A53u, .button_lo = 0x30353Cu, .button_text = 0xD0D4DAu,
		.start_hi = 0xAEB8C4u, .start_lo = 0x7E8894u, .start_text = 0x181A1Eu,
		.tray = 0x20242Au,
		.dialog_frame = 0x707880u,
	},
	{
		.name = "Slate",
		.note = "a dark terminal: near-black, one teal accent, nothing shouting",
		.desktop = 0x1A1F24u,
		.taskbar_top = 0x2A3138u, .taskbar_bottom = 0x1E242Au, .deck_text = 0xC8D2DAu,
		.accent = 0x3FB8A6u, .accent_text = 0x0E1416u,
		.window_bg = 0x14191Eu, .window_text = 0xD6DEE6u,
		.frame = 0x2C343Cu, .frame_focus = 0x3FB8A6u,
		.title_top = 0x232A31u, .title_bottom = 0x1A2026u,
		.title_focus_top = 0x27313Au, .title_focus_bottom = 0x1C242Bu,
		.title_text = 0xDCE6EEu,
		.button_hi = 0x2B333Bu, .button_lo = 0x1E252Bu, .button_text = 0xC8D2DAu,
		.start_hi = 0x3FB8A6u, .start_lo = 0x2A8577u, .start_text = 0x0E1416u,
		.tray = 0x11161Au,
		.dialog_frame = 0x2A3A3Eu,
	},
	{
		.name = "Paper",
		.note = "light and warm, one blue accent, for daylight",
		.desktop = 0xD8D4CCu,
		.taskbar_top = 0xEDEAE3u, .taskbar_bottom = 0xD5D1C8u, .deck_text = 0x2A2E33u,
		.accent = 0x2F6FBFu, .accent_text = 0xFFFFFFu,
		.window_bg = 0xF7F5F0u, .window_text = 0x23282Eu,
		.frame = 0xC9C4BAu, .frame_focus = 0x2F6FBFu,
		.title_top = 0xE6E2D9u, .title_bottom = 0xD8D3C9u,
		.title_focus_top = 0xE2E7EFu, .title_focus_bottom = 0xD3DAE4u,
		.title_text = 0x2A2E33u,
		.button_hi = 0xEFEDE7u, .button_lo = 0xDCD8CFu, .button_text = 0x23282Eu,
		.start_hi = 0x2F6FBFu, .start_lo = 0x245896u, .start_text = 0xFFFFFFu,
		.tray = 0xE4E0D8u,
		.dialog_frame = 0xB8B2A6u,
	},
};

static unsigned current;

/* The theme a session starts with belongs to the profile that was chosen at logon, so a second
 * user does not inherit the first one's desktop. Adding a third user stays a data change: a name
 * and a theme index in the profile table. */
void theme_init(void)
{
	unsigned t = 0;
	const struct eb_profile *p = eb_profile_at(eb_profile_current());

	if (p && p->theme < THEME_COUNT)
		t = p->theme;
	current = t;
}

unsigned theme_count(void)
{
	return THEME_COUNT;
}

const struct gui_theme *theme_at(unsigned i)
{
	return i < THEME_COUNT ? &themes[i] : &themes[0];
}

const struct gui_theme *theme_current(void)
{
	return &themes[current];
}

unsigned theme_current_index(void)
{
	return current;
}

bool theme_select(unsigned index)
{
	if (index >= THEME_COUNT)
		return false;
	current = index;
	return true;
}

static char fold(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

bool theme_select_name(const char *name)
{
	if (!name || !name[0])
		return false;
	for (unsigned i = 0; i < THEME_COUNT; i++) {
		size_t k = 0;
		while (themes[i].name[k] && fold(themes[i].name[k]) == fold(name[k]))
			k++;
		if (!themes[i].name[k] && !name[k]) {
			current = i;
			return true;
		}
	}
	return false;
}

/* Built from the table, because a hand-written list went stale the day Slate and Paper were
 * added and left the help line naming three themes out of five. */
const char *theme_names(void)
{
	static char buf[128];
	size_t n = 0;
	for (unsigned i = 0; i < THEME_COUNT; i++) {
		if (i && n + 2 < sizeof buf) {
			buf[n++] = ',';
			buf[n++] = ' ';
		}
		for (const char *p = themes[i].name; *p && n + 1 < sizeof buf; p++)
			buf[n++] = *p;
	}
	buf[n] = '\0';
	return buf;
}
