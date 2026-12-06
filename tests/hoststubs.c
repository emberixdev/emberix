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

/* A host build has no ring 3, so there is never a fault to report; the verdict function that
 * reads it is still compiled into the smoke harness and tested with facts the test supplies. */
void cup_last_fault(uint32_t *vector, uint64_t *error, uint64_t *rip, uint64_t *cr2)
{
	if (vector) *vector = 0;
	if (error) *error = 0;
	if (rip) *rip = 0;
	if (cr2) *cr2 = 0;
}
