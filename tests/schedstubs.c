/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Host stand-ins for the scheduler test: memory comes from malloc, the clock is a number
 * the test sets, and a context switch is recorded instead of changing stacks. Nothing here
 * is clever; its job is to make sched.c runnable on the host without a kernel underneath.
 */
#include <stdlib.h>
#include <string.h>
#include <kernel.h>
#include "sched.h"

#define SCHED_TEST_SWITCH_MAX 64

/* ---- memory: an identity-mapped "physical" allocator ---- */

uint64_t pmm_alloc_zero(unsigned order)
{
	size_t bytes = (size_t)PAGE_SIZE << order;
	void *p = NULL;
	if (posix_memalign(&p, PAGE_SIZE, bytes) != 0 || !p)
		return 0;
	memset(p, 0, bytes);
	return (uint64_t)(uintptr_t)p;          /* pmm_p2v maps it straight back */
}

void *pmm_p2v(uint64_t phys) { return (void *)(uintptr_t)phys; }

void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *p) { free(p); }

/* ---- the clock the tick reads ---- */

uint64_t sched_test_now_ns;

uint64_t eclock_monotonic_ns(void) { return sched_test_now_ns; }

/* ---- the switch the test can see ---- */

struct thread *sched_test_prev[SCHED_TEST_SWITCH_MAX];
struct thread *sched_test_next[SCHED_TEST_SWITCH_MAX];
unsigned sched_test_switch_count;

void sched_test_switch(struct thread *prev, struct thread *next)
{
	if (sched_test_switch_count < SCHED_TEST_SWITCH_MAX) {
		sched_test_prev[sched_test_switch_count] = prev;
		sched_test_next[sched_test_switch_count] = next;
	}
	sched_test_switch_count++;
}
