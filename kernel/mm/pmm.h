/* SPDX-License-Identifier: Apache-2.0 */
/* Physical memory manager: buddy allocator over the normalised memory map. */
#ifndef MM_PMM_H
#define MM_PMM_H
#include <emberix/types.h>
#include "../core/memmap.h"

#define PMM_MAX_ORDER 10                    /* largest block: 4 MiB */
#define PMM_MIN_PHYS  (1 * MIB)             /* the first MiB is never handed out */
#define PMM_MAX_PHYS  (64 * GIB)            /* RAM above this is ignored for now */

struct pmm_stats {
	uint64_t managed_pages;                 /* pages given to the allocator at boot */
	uint64_t free_pages;
	uint64_t meta_pages;                    /* pages used for the allocator's own bookkeeping */
	uint64_t free_blocks[PMM_MAX_ORDER + 1];
};

/*
 * phys_offset: virtual = physical + phys_offset (0 in the kernel, which identity maps RAM;
 * host tests point it at an arena). Returns false if there is no usable memory.
 */
bool pmm_init(const struct memmap *mm, uintptr_t phys_offset);
bool pmm_ready(void);

/* Order n = 2^n contiguous, naturally aligned pages. Returns 0 on failure. */
uint64_t pmm_alloc(unsigned order);
uint64_t pmm_alloc_zero(unsigned order);
/* Returns false (and changes nothing) on a bad address, wrong order or double free. */
bool pmm_free(uint64_t phys, unsigned order);

void *pmm_p2v(uint64_t phys);
void pmm_get_stats(struct pmm_stats *s);
/* Walks every free list and the metadata and checks they agree. Used by tests and boot. */
bool pmm_check(void);

#endif
