/* SPDX-License-Identifier: Apache-2.0 */
#ifndef MM_HEAP_H
#define MM_HEAP_H
#include <emberix/types.h>

#define HEAP_MAX_SLAB_SIZE 2016
#define HEAP_MAX_ALLOC     ((4 * MIB) - 64)

struct heap_stats {
	uint64_t slab_pages;       /* pages currently owned by slab caches */
	uint64_t large_pages;      /* pages currently owned by large allocations */
	uint64_t allocs, frees;
	uint64_t failures;
};

void heap_init(void);
void *kmalloc(size_t size);            /* 16-byte aligned; NULL on failure or size 0 / too big */
void *kzalloc(size_t size);
void kfree(void *p);                   /* kfree(NULL) is fine; a bad pointer panics, never corrupts */
size_t ksize(const void *p);           /* usable bytes behind p */
void heap_get_stats(struct heap_stats *s);
bool heap_check(void);

#endif
