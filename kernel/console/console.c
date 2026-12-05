/* SPDX-License-Identifier: Apache-2.0 */
/* Console multiplexer: every byte goes to the serial port and the framebuffer. */
#include <kernel.h>
#include "fbcon.h"
#include "../arch/x86_64/cpu.h"

void console_attach_serial(void) { serial_init(); }

void console_putc(char c)
{
	serial_putc(c);
	fbcon_putc(c);
}

void console_set_color(uint32_t fg, uint32_t bg) { fbcon_set_color(fg, bg); }
void console_clear(void) { fbcon_clear(); }
