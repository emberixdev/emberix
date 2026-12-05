/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include <kernel.h>
#include "../kernel/mm/pmm.h"
#include "../kernel/mm/heap.h"
#include "harness.h"

#define ARENA (64 * MIB)
static struct memmap mm;
static uint64_t rs = 99;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }

struct obj { uint8_t *p; size_t n; uint8_t tag; };

static void fill(struct obj *o) { memset(o->p, o->tag, o->n); }
static bool intact(const struct obj *o)
{
	for (size_t i = 0; i < o->n; i++)
		if (o->p[i] != o->tag) return false;
	return true;
}

int main(void)
{
	uint8_t *arena = aligned_alloc(4096, ARENA);
	struct mm_raw raw[] = { { 0x100000, ARENA - 0x100000, MEM_USABLE } };
	CHECK(memmap_build(&mm, raw, 1));
	CHECK(pmm_init(&mm, (uintptr_t)arena));
	heap_init();
	struct pmm_stats st0, st1;
	pmm_get_stats(&st0);

	CHECK(kmalloc(0) == NULL);
	CHECK(kmalloc(HEAP_MAX_ALLOC + 1) == NULL);
	kfree(NULL);

	/* Every size 1..2100: aligned, usable size large enough, writable end to end. */
	for (size_t n = 1; n <= 2100; n++) {
		uint8_t *p = kmalloc(n);
		CHECK(p && ((uintptr_t)p & 15) == 0 && ksize(p) >= n);
		memset(p, 0x5A, n);
		kfree(p);
	}
	uint8_t *z = kzalloc(3000);
	bool allz = true;
	for (int i = 0; i < 3000; i++) allz &= z[i] == 0;
	CHECK(allz);
	kfree(z);

	/* Big ones. */
	uint8_t *b1 = kmalloc(100 * 1024);
	uint8_t *b2 = kmalloc(HEAP_MAX_ALLOC);
	CHECK(b1 && b2 && ksize(b1) >= 100 * 1024 && ksize(b2) >= HEAP_MAX_ALLOC);
	memset(b1, 1, 100 * 1024); memset(b2, 2, HEAP_MAX_ALLOC);
	kfree(b1); kfree(b2);

	/* Random workload, sizes skewed small, contents verified on free. */
	static struct obj live[4096];
	for (int it = 0; it < 400000; it++) {
		int s = (int)(rnd() % 4096);
		struct obj *o = &live[s];
		if (o->p) {
			CHECK(intact(o));
			kfree(o->p);
			o->p = NULL;
		} else {
			uint64_t r = rnd() % 1000;
			size_t n = r < 700 ? 1 + rnd() % 128 : r < 950 ? 1 + rnd() % 2016 : 2017 + rnd() % 40000;
			o->p = kmalloc(n);
			if (!o->p) continue;
			o->n = n; o->tag = (uint8_t)(1 + rnd() % 250);
			fill(o);
		}
		if (it % 50000 == 0) { CHECK(heap_check()); CHECK(pmm_check()); }
	}
	/* No two live objects overlap. */
	for (int i = 0; i < 4096; i++) {
		if (!live[i].p) continue;
		CHECK(intact(&live[i]));
	}
	struct heap_stats hs;
	heap_get_stats(&hs);
	CHECK(hs.allocs > 100000 && hs.allocs - hs.frees < 4096 + 1);
	for (int i = 0; i < 4096; i++)
		if (live[i].p) { kfree(live[i].p); live[i].p = NULL; }
	CHECK(heap_check());
	CHECK(pmm_check());
	heap_get_stats(&hs);
	CHECK(hs.large_pages == 0);
	CHECK(hs.slab_pages <= 14);               /* at most one resident partial slab per cache */
	pmm_get_stats(&st1);
	CHECK(st0.free_pages - st1.free_pages == hs.slab_pages);
	printf("  %llu allocs, %llu failures, %llu slab pages left resident\n",
	       (unsigned long long)hs.allocs, (unsigned long long)hs.failures,
	       (unsigned long long)hs.slab_pages);
	/*
	 * A double free has to be named, not silently aliased: the second free panics. The panic
	 * aborts, so it runs in a child process and the parent checks the child died on it.
	 */
	fflush(NULL);
	pid_t pid = fork();
	CHECK(pid >= 0);
	if (pid == 0) {
		/* two objects in the same slab, so the slab still has a live object when the second
		 * free of the first one arrives: the accounting alone cannot see that, the freelist
		 * walk can */
		uint8_t *d = kmalloc(32), *e = kmalloc(32);
		if (!d || !e)
			_exit(2);
		kfree(d);
		kfree(d);                      /* the panic this test is about */
		_exit(0);                      /* not reached */
	}
	int status = 0;
	CHECK(waitpid(pid, &status, 0) == pid);
	CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);

	/* and freeing different objects, and reusing freed memory, is still fine */
	uint8_t *a = kmalloc(64), *b = kmalloc(64), *c = kmalloc(64);
	CHECK(a && b && c && a != b && b != c && a != c);
	kfree(b);
	kfree(a);
	uint8_t *d2 = kmalloc(64);
	CHECK(d2 == a || d2 == b);
	kfree(c);
	kfree(d2);
	CHECK(heap_check());

	free(arena);
	TEST_DONE();
}
