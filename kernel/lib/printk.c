/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "../arch/x86_64/cpu.h"

/* The console object is in the GUI's Spark side, which the host tests do not link. */
extern bool sparkgui_console_owned(void) __attribute__((weak));

/* A panic outranks the program that owns the screen: the machine is dead, and a failure nobody
 * can see is the worst outcome there is. Everything else waits for the console to be released. */
static bool panic_mode;

void console_panic_takeover(void) { panic_mode = true; }

/* Who owns the screen. The boot owns it while it is bringing the machine up, because a failure
 * nobody can see is the worst outcome there is - so boot lines paint. The moment a screen that is
 * not the log takes it (the chooser, the desktop, or a program's console) the kernel's own lines go
 * to the log and nowhere else. This is a property of the console, not a rule for callers: a log
 * line printed from anywhere, on any cadence, can no longer erase the screen a person is looking
 * at. Only a panic takes it back, because a dead machine must say so on the screen it died on. */
static bool boot_owns_screen = true;

void console_screen_handoff(void) { boot_owns_screen = false; }
void console_screen_reclaim(void) { boot_owns_screen = true; }

static void con_put(char c, void *ctx)
{
	(void)ctx;
	/* While a console program owns the screen, the kernel writes to the log and nowhere else.
	 * A message from the system must not paint over a program that owns the screen - no status
	 * line, no warning, no popup. If something genuinely has to reach the person it waits until
	 * the console is released; the console program decides what the person sees. */
	if (!panic_mode &&
	    (!boot_owns_screen || (sparkgui_console_owned && sparkgui_console_owned()))) {
		serial_putc(c);
		return;
	}
	console_putc(c);
}

int kvprintf(const char *fmt, va_list ap)
{
	return kvformat(con_put, NULL, fmt, ap);
}

int kprintf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = kvprintf(fmt, ap);
	va_end(ap);
	return n;
}
