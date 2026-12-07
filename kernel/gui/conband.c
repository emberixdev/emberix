/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include <emberix/version.h>
#include "../console/fbcon.h"
#include "../fs/vfs.h"
#include "../image/image.h"
#include "conband.h"
#include "mark.h"
#include "surface.h"
#include "text.h"

static const char escape_hint[] = "Ctrl+Alt+F10 returns to the desktop";

const char *conband_escape_hint(void) { return escape_hint; }

/* One description field: the value of "key=" in the owner's blob, or NULL. The kernel has no
 * strchr or strncmp, so the scan is done here rather than growing the string library for it. */
static const char *field(const char *header, const char *key, char *out, size_t cap)
{
	size_t klen = strlen(key);
	for (const char *p = header; p && *p; ) {
		const char *eol = p;
		while (*eol && *eol != '\n')
			eol++;
		size_t len = (size_t)(eol - p);
		bool match = len > klen;
		for (size_t i = 0; match && i < klen; i++)
			if (p[i] != key[i])
				match = false;
		if (match && p[klen] == '=') {
			size_t n = len - klen - 1;
			if (n >= cap)
				n = cap - 1;
			memcpy(out, p + klen + 1, n);
			out[n] = '\0';
			return out;
		}
		p = *eol ? eol + 1 : NULL;
	}
	return NULL;
}

/* The logo: a path in the tree is decoded and scaled to the band's height. Anything that does not
 * resolve or does not decode falls back to the mark, which is drawn rather than loaded - so the
 * band always carries the system's mark, whatever the program asked for. */
static bool draw_logo(struct surface *s, int x, int y, int size, const char *path)
{
	static uint8_t bytes[96 * 1024];
	static uint32_t pool[CONBAND_MARK * CONBAND_MARK];

	if (path && path[0]) {
		int node = vfs_find(path);
		if (node >= 0 && !vfs_is_dir(node)) {
			size_t n = vfs_size(node);
			if (n > 0 && n <= sizeof(bytes) && vfs_read(node, 0, bytes, n) == n) {
				struct image img;
				if (img_decode(bytes, n, &img, pool,
					       sizeof(pool) / sizeof(pool[0])) == IMG_OK &&
				    img.w > 0 && img.h > 0) {
					/* nearest neighbour, whole picture into the square */
					for (int dy = 0; dy < size; dy++) {
						int sy = dy * img.h / size;
						for (int dx = 0; dx < size; dx++) {
							int sx = dx * img.w / size;
							uint32_t px = img.px[sy * img.w + sx];
							if ((px >> 24) < 128)
								continue;   /* transparent */
							gui_pixel(s, x + dx, y + dy, px & 0xFFFFFFu);
						}
					}
					return true;
				}
			}
		}
	}
	mark_draw(s, x, y, size, &mark_ink_bright);
	return false;
}

/* The band's last header, so a repaint draws the same band it drew before. */
static char band_header[384];

/* One function that decides what the console looks like: the system's band and the program's grid,
 * from the console's own state, in one pass. Everything that needs the console to appear - the
 * handover, a redraw, the return from a program - comes through here. */
void console_paint(const char *header)
{
	conband_show(header ? header : band_header);
	fbcon_paint();
}

void conband_show(const char *header)
{
	if (header)
		ksnprintf(band_header, sizeof(band_header), "%s", header);
	else
		band_header[0] = '\0';
	int w = 0, h = 0, pitch = 0;
	uint32_t *fb = fbcon_framebuffer(&w, &h, &pitch);
	if (!fb || !w || !h)
		return;
	(void)fbcon_set_top(CONBAND_H);

	struct surface s;
	surf_init(&s, fb, w, h, pitch / 4);

	const uint32_t bg = 0x14181Fu, fg = 0xE6E9EEu, dim = 0xA8B0BCu, rule = 0x3A4250u;
	gui_fill_rect(&s, 0, 0, w, CONBAND_H, bg);

	char logo[64] = "", title[96] = "", machine[96] = "", summary[128] = "", rules[8] = "";
	if (header && header[0]) {
		(void)field(header, "logo", logo, sizeof(logo));
		(void)field(header, "title", title, sizeof(title));
		(void)field(header, "machine", machine, sizeof(machine));
		(void)field(header, "summary", summary, sizeof(summary));
		(void)field(header, "rule", rules, sizeof(rules));
	}
	if (!title[0])
		ksnprintf(title, sizeof(title), "Emberix command console");
	if (!machine[0])
		ksnprintf(machine, sizeof(machine), "%s   %dx%d   x86-64", EMBERIX_VERSION, w, h);
	if (!summary[0])
		ksnprintf(summary, sizeof(summary), "The shell below is a program, not the kernel.");

	(void)draw_logo(&s, 8, (CONBAND_H - CONBAND_MARK) / 2, CONBAND_MARK, logo);

	int x = 8 + CONBAND_MARK + 12;
	fnt_draw(&s, &font_title, x, 6, title, strlen(title), fg);

	int mw = fnt_width(&font_small, machine, strlen(machine));
	fnt_draw(&s, &font_small, w - 12 - mw, 12, machine, strlen(machine), dim);

	fnt_draw(&s, &font_small, x, 34, summary, strlen(summary), dim);
	int hw = fnt_width(&font_bold, escape_hint, strlen(escape_hint));
	fnt_draw(&s, &font_bold, w - 12 - hw, 34, escape_hint, strlen(escape_hint), fg);

	bool want_rule = !(rules[0] == '0');
	if (want_rule)
		gui_fill_rect(&s, 0, CONBAND_H - 3, w, 3, rule);
}

void conband_hide(void)
{
	(void)fbcon_set_top(0);
}
