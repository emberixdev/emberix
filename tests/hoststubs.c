/* SPDX-License-Identifier: Apache-2.0 */
/* Host-side stand-ins for kernel symbols that a test does not need to be real. */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <kernel.h>

char __kernel_start[1] __attribute__((weak));
char __kernel_end[1] __attribute__((weak));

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
