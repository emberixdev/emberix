/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The logon screen: a chooser, not a lock. It lists the profiles, lets a person pick one, and says
 * in its own text that it protects nothing. Returns the index chosen, or -1 when there is no
 * framebuffer to draw on.
 */
#ifndef GUI_LOGON_H
#define GUI_LOGON_H

int logon_run(void);

/* Which profile a pixel row lands on: -1 when it lands on nothing. Pure, so the click arithmetic
 * can be checked on the host against synthetic mouse packets - the QEMU harness delivers no mouse
 * motion, so the device path cannot prove this part and the arithmetic has to be proved alone. */
static inline int logon_row_at(int y, int height, unsigned rows, unsigned first_row, unsigned count)
{
	if (height <= 0 || !rows || y < 0 || !count)
		return -1;
	unsigned row = (unsigned)y * rows / (unsigned)height;
	if (row < first_row || row >= first_row + count)
		return -1;
	return (int)(row - first_row);
}

#endif
