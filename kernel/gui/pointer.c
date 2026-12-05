/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pointer.h"
#include "mouse.h"
#include "wm.h"

static bool last_left, last_right;
static bool have_last;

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
