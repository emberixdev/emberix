/* SPDX-License-Identifier: Apache-2.0 */
/* Host-side stand-ins for kernel symbols that a test does not need to be real. */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <kernel.h>

char __kernel_start[1] __attribute__((weak));
char __kernel_end[1] __attribute__((weak));

/* The kernel's log line, on stderr: a unit test has no text console to write to, and a line
 * that a kernel file prints at startup is part of what the test is looking at. */
int kprintf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vfprintf(stderr, fmt, ap);
	va_end(ap);
	return n;
}

/* A kernel panic inside a unit test is a test failure. */
void kpanic(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "  KPANIC: ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
	abort();
}

/* A host build has no ring 3, so there is never a fault to report; the verdict function that
 * reads it is still compiled into the smoke harness and tested with facts the test supplies. */
void cup_last_fault(uint32_t *vector, uint64_t *error, uint64_t *rip, uint64_t *cr2)
{
	if (vector) *vector = 0;
	if (error) *error = 0;
	if (rip) *rip = 0;
	if (cr2) *cr2 = 0;
}

/* The console a host build has none of: the GUI's console object writes through the same two
 * calls the boot log uses, so a host test links these no-ops instead of a framebuffer. Weak, so
 * a test that wants to watch the output can define its own. */
__attribute__((weak)) void console_putc(char c) { (void)c; }
__attribute__((weak)) void console_clear(void) { }

/* A host build has no Cup running and no ring 3 to enter. The callback path in the gate needs
 * both, so here it is a stub that returns 0 rather than a pretend call into the test's own
 * memory dressed up as one: a host test can check what the CRT decides, not that a callback
 * happened. Weak, so a test that wants to watch the call can define its own. */
struct cup;
__attribute__((weak)) struct cup *cup_current(void) { return 0; }
__attribute__((weak)) uint64_t w32_callback_call(struct cup *c, uint64_t target)
{
	(void)c;
	(void)target;
	return 0;
}
