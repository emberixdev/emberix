/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <stdlib.h>
#include <kernel.h>
#include "../kernel/mm/pmm.h"
#include "harness.h"

#define ARENA (48 * MIB)

static struct memmap mm;

static uint64_t rnd_state = 12345;
static uint64_t rnd(void)
{
	rnd_state ^= rnd_state << 13; rnd_state ^= rnd_state >> 7; rnd_state ^= rnd_state << 17;
	return rnd_state;
}

int main(void)
{
	uint8_t *arena = aligned_alloc(4096, ARENA);
	CHECK(arena != NULL);
	memset(arena, 0xAA, ARENA);

	struct mm_raw raw[] = {
		{ 0x0, 0x9F000, MEM_USABLE },              /* below 1 MiB: must be ignored */
		{ 0x100000, 19 * MIB, MEM_USABLE },        /* 1..20 MiB */
		{ 20 * MIB, 4 * MIB, MEM_RESERVED },       /* hole */
		{ 24 * MIB, 24 * MIB, MEM_USABLE },        /* 24..48 MiB */
		{ 0x200000, 0x30000, MEM_KERNEL },         /* kernel inside the first usable range */
	};
	CHECK(memmap_build(&mm, raw, 5));
	CHECK(pmm_init(&mm, (uintptr_t)arena));
	CHECK(pmm_check());

	struct pmm_stats st;
	pmm_get_stats(&st);
	uint64_t want = mm.total[MEM_USABLE] / PAGE_SIZE;
	/* usable pages minus anything below 1 MiB minus the metadata table */
	uint64_t below = 0;
	for (size_t i = 0; i < mm.count; i++)
		if (mm.r[i].type == MEM_USABLE && mm.r[i].base < MIB)
			below += (MIB - mm.r[i].base < mm.r[i].length ? MIB - mm.r[i].base : mm.r[i].length) / PAGE_SIZE;
	CHECK(st.managed_pages == want - below - st.meta_pages);
	CHECK(st.free_pages == st.managed_pages);
	printf("  managed %llu pages, meta %llu pages\n", (unsigned long long)st.managed_pages,
	       (unsigned long long)st.meta_pages);

	/* Nothing below 1 MiB and nothing in the kernel or the hole is ever handed out. */
	uint64_t p = pmm_alloc(0);
	CHECK(p >= MIB);
	CHECK(pmm_free(p, 0));

	/* Alignment of every order. */
	for (unsigned o = 0; o <= PMM_MAX_ORDER; o++) {
		uint64_t b = pmm_alloc(o);
		CHECK(b != 0 && (b & ((PAGE_SIZE << o) - 1)) == 0);
		CHECK(b >= MIB && !(b + (PAGE_SIZE << o) > 0x200000 && b < 0x230000));
		CHECK(!(b + (PAGE_SIZE << o) > 20 * MIB && b < 24 * MIB));
		CHECK(pmm_free(b, o));
	}
	CHECK(pmm_alloc(PMM_MAX_ORDER + 1) == 0);

	/* Bad frees are rejected and change nothing. */
	uint64_t a = pmm_alloc(2);
	CHECK(!pmm_free(a, 1));            /* wrong order */
	CHECK(!pmm_free(a + PAGE_SIZE, 0));/* not a block head */
	CHECK(!pmm_free(a + 1, 2));        /* misaligned */
	CHECK(!pmm_free(0x500, 0));        /* outside */
	CHECK(pmm_free(a, 2));
	CHECK(!pmm_free(a, 2));            /* double free */
	CHECK(pmm_check());

	/* Exhaust with single pages, check uniqueness, free everything: must coalesce fully. */
	uint64_t total = st.free_pages;
	uint64_t *got = malloc(total * sizeof(*got));
	uint8_t *seen = calloc(ARENA / PAGE_SIZE, 1);
	uint64_t n = 0;
	for (;;) {
		uint64_t q = pmm_alloc(0);
		if (!q) break;
		CHECK(!seen[q / PAGE_SIZE]);
		seen[q / PAGE_SIZE] = 1;
		got[n++] = q;
	}
	CHECK(n == total);
	pmm_get_stats(&st);
	CHECK(st.free_pages == 0);
	/* free in a shuffled order */
	for (uint64_t i = n - 1; i > 0; i--) {
		uint64_t j = rnd() % (i + 1);
		uint64_t t = got[i]; got[i] = got[j]; got[j] = t;
	}
	for (uint64_t i = 0; i < n; i++)
		CHECK(pmm_free(got[i], 0));
	CHECK(pmm_check());
	pmm_get_stats(&st);
	CHECK(st.free_pages == total);
	uint64_t big = 0;
	for (unsigned o = 0; o <= PMM_MAX_ORDER; o++)
		big += st.free_blocks[o] << o;
	CHECK(big == total);
	CHECK(st.free_blocks[0] <= 2 && st.free_blocks[1] <= 2);   /* fully merged back */
	free(got);

	/* Random mixed workload with content checks. */
	struct { uint64_t p; unsigned o; uint8_t tag; } live[512];
	memset(live, 0, sizeof(live));
	for (int it = 0; it < 200000; it++) {
		int s = (int)(rnd() % 512);
		if (live[s].p) {
			size_t len = PAGE_SIZE << live[s].o;
			uint8_t *m = arena + live[s].p;
			CHECK(m[0] == live[s].tag && m[len - 1] == live[s].tag);
			CHECK(pmm_free(live[s].p, live[s].o));
			live[s].p = 0;
		} else {
			unsigned o = (unsigned)(rnd() % 100 < 90 ? rnd() % 3 : rnd() % 7);
			uint64_t q = pmm_alloc_zero(o);
			if (!q) continue;
			uint8_t *m = arena + q;
			CHECK(m[0] == 0 && m[(PAGE_SIZE << o) - 1] == 0);
			uint8_t tag = (uint8_t)(1 + rnd() % 250);
			m[0] = m[(PAGE_SIZE << o) - 1] = tag;
			live[s].p = q; live[s].o = o; live[s].tag = tag;
		}
		if (it % 20000 == 0)
			CHECK(pmm_check());
	}
	for (int s = 0; s < 512; s++)
		if (live[s].p) CHECK(pmm_free(live[s].p, live[s].o));
	CHECK(pmm_check());
	pmm_get_stats(&st);
	CHECK(st.free_pages == total);
	free(seen);
	free(arena);
	TEST_DONE();
}
