/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "mouse.h"

void mouse_init(struct mouse_state *m, int w, int h)
{
	if (!m)
		return;
	memset(m, 0, sizeof(*m));
	m->speed = 5;
	m->w = w > 0 ? w : 1;
	m->h = h > 0 ? h : 1;
	/* start in the middle, which is where a person looks first */
	m->x = m->w / 2;
	m->y = m->h / 2;
}

void mouse_set_wheel(struct mouse_state *m, bool on)
{
	if (m)
		m->wheel_mode = on;
}

void mouse_set_speed(struct mouse_state *m, unsigned speed)
{
	if (!m)
		return;
	if (speed < 1)
		speed = 1;
	if (speed > 10)
		speed = 10;
	m->speed = speed;
}

bool mouse_buttons(const struct mouse_state *m)
{
	return m && (m->left || m->right || m->middle);
}

/*
 * The packet: byte 0 carries the three button bits, two sign bits, two overflow bits and a
 * "this is a packet" bit; bytes 1 and 2 are the X and Y motion. Motion is nine bits wide, so
 * the sign lives in the flags and the byte is the low eight: the value is byte - 256 when the
 * sign bit is set. An overflow bit means the counter ran past what a packet can carry, so the
 * motion is dropped (the buttons in the same packet are still good).
 */
bool mouse_packet(struct mouse_state *m, uint8_t byte)
{
	if (!m)
		return false;
	if (m->have == 0) {
		if (!(byte & 0x08)) {
			m->resyncs++;
			return false;
		}
		m->buf[0] = byte;
		m->have = 1;
		return false;
	}
	m->buf[m->have++] = byte;
	unsigned need = m->wheel_mode ? 4 : 3;
	if (m->have < need)
		return false;
	m->have = 0;
	if (m->wheel_mode)
		m->wheel = (int8_t)m->buf[3];

	uint8_t flags = m->buf[0];
	m->left = (flags & 0x01) != 0;
	m->right = (flags & 0x02) != 0;
	m->middle = (flags & 0x04) != 0;
	m->packets++;
	if (flags & 0xC0) {
		m->overflows++;         /* motion lost, buttons kept */
		return true;
	}
	int dx = (flags & 0x10) ? (int)m->buf[1] - 256 : (int)m->buf[1];
	int dy = (flags & 0x20) ? (int)m->buf[2] - 256 : (int)m->buf[2];
	/* The pointer's speed: a base scale from the setting, and a further push for a fast flick.
	 * Small moves stay precise (a click on a close box), large ones cross the screen. */
	int mag = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
	int boost = mag > 12 ? 3 : 2;
	/* Sixths of a pixel are carried between packets. Truncating each packet on its own made
	 * the lowest speed settings round every small move to nothing - at speed 1 a one-count
	 * move scaled to 2/6 of a pixel and was thrown away, so the pointer stood still. */
	m->acc_x += dx * (int)m->speed * boost;
	m->acc_y += dy * (int)m->speed * boost;
	int step_x = m->acc_x / 6, step_y = m->acc_y / 6;
	m->acc_x -= step_x * 6;
	m->acc_y -= step_y * 6;
	m->x += step_x;
	m->y -= step_y;                 /* the mouse's Y grows up, the screen's grows down */
	if (m->x < 0)
		m->x = 0;
	if (m->x > m->w - 1)
		m->x = m->w - 1;
	if (m->y < 0)
		m->y = 0;
	if (m->y > m->h - 1)
		m->y = m->h - 1;
	m->moved = true;
	return true;
}

unsigned mouse_pump(struct mouse_state *m, const struct kbd_port *port, unsigned budget)
{
	if (!m || !port || !port->status || !port->read || budget == 0)
		return 0;
	unsigned n = 0;
	while (n < budget) {
		uint8_t status = port->status(port->ctx);
		if (!(status & KBD_STATUS_DATA))
			break;
		uint8_t byte = port->read(port->ctx);
		n++;
		/* a key byte belongs to the keyboard's pump, and a timeout byte to nobody */
		if (!(status & KBD_STATUS_AUX) || (status & KBD_STATUS_TIMEOUT))
			continue;
		(void)mouse_packet(m, byte);
	}
	return n;
}
