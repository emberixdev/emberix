/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pointer.h"
#include "mouse.h"
#include "wm.h"

/* The serial port, for the log line below. Declared here rather than pulled in through cpu.h, so a
 * host build of this file does not need the machine's headers. */
extern void serial_putc(char c);

static bool last_left, last_right;
static bool have_last;

/* Where the pointer is, on the serial log and nowhere else. A harness that aims a click has to read
 * back the position it actually reached: the driver carries fractions of a pixel between packets,
 * so a counted move is only ever approximately right, and a test that assumes it is exact picks a
 * different row on a different boot. kprintf would paint this over the taskbar, so it goes to the
 * serial port, where the person at the machine never sees it. */
static int logged_x = -1, logged_y = -1;

static void log_pointer(int x, int y)
{
	if (x == logged_x && y == logged_y)
		return;
	logged_x = x;
	logged_y = y;
	char b[32];
	ksnprintf(b, sizeof(b), "pointer %d,%d\n", x, y);
	for (const char *p = b; *p; p++)
		serial_putc(*p);
}

void pointer_reset(void)
{
	last_left = last_right = false;
	have_last = false;
}

bool pointer_apply(struct mouse_state *m)
{
	if (!m)
		return false;
	bool changed = m->moved || !have_last || m->left != last_left || m->right != last_right;
	if (!changed)
		return false;
	log_pointer(m->x, m->y);
	wm_mouse_move(m->x, m->y);
	wm_mouse_buttons(m->x, m->y, m->left, m->right);
	m->moved = false;
	last_left = m->left;
	last_right = m->right;
	have_last = true;
	return true;
}

bool pointer_wheel(struct mouse_state *m)
{
	if (!m || m->wheel == 0)
		return false;
	struct wm_window *f = wm_focused();
	bool scrolled = false;
	if (f) {
		wm_scroll(f, -(int)m->wheel * 3);
		scrolled = true;
	}
	m->wheel = 0;
	return scrolled;
}
