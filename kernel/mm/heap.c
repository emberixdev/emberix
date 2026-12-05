/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Kernel heap: slab caches for small sizes, whole buddy blocks for big ones.
 *
 * Every allocation lives in a page (slab) or block (large) that starts with a 64-byte
 * header. kfree() masks the pointer down to its page, reads the header, and knows
 * the owner in O(1): no per-object headers, no search. Size lookup is a table.
 * Slabs return to the buddy allocator once empty, except the last partial one of a cache
 * (hysteresis, so alloc/free ping-pong does not hit the page allocator).
 * No locks: single CPU until Milestone 3 (then per-CPU magazines in front of the caches).
 */
#include <kernel.h>
#include "pmm.h"
#include "heap.h"

#define HDR 64
#define MAGIC_SLAB  0x534C4142u   /* "SLAB" */
#define MAGIC_LARGE 0x4C415247u   /* "LARG" */

struct slab {
	uint32_t magic;
	uint16_t cache;
	uint16_t pad;
	uint32_t inuse;
	uint32_t capacity;
	uint32_t bump;             /* next never-used object offset */
	uint32_t objsize;
	void *freelist;
	struct slab *next, *prev;  /* partial list links */
	bool on_list;
};

struct large {
	uint32_t magic;
	uint32_t order;
	uint64_t size;
};

_Static_assert(sizeof(struct slab) <= HDR && sizeof(struct large) <= HDR, "header too big");

static const uint16_t class_size[] = { 16, 32, 48, 64, 96, 128, 192, 256, 384, 512, 672, 1008, 1344, 2016 };
#define NCLASS ARRAY_SIZE(class_size)

static struct slab *partial[NCLASS];
static uint8_t size_class[HEAP_MAX_SLAB_SIZE / 16 + 1];
static struct heap_stats H;
static bool ready;

void heap_init(void)
{
	/* The table has to reach HEAP_MAX_SLAB_SIZE, or kmalloc would pick a class too small for
	 * the object it was asked for. Both are compile-time constants in two files, so the pair is
	 * checked here rather than trusted. */
	if (class_size[NCLASS - 1] != HEAP_MAX_SLAB_SIZE)
		kpanic("heap: largest class is %u bytes but HEAP_MAX_SLAB_SIZE is %u",
		       (unsigned)class_size[NCLASS - 1], (unsigned)HEAP_MAX_SLAB_SIZE);
	unsigned c = 0;
	for (unsigned i = 0; i <= HEAP_MAX_SLAB_SIZE / 16; i++) {
		while (c + 1 < NCLASS && class_size[c] < i * 16)
			c++;                       /* bounded: a table edit cannot walk off the array */
		size_class[i] = (uint8_t)c;
	}
	ready = true;
}

static void plist_add(struct slab *s)
{
	s->prev = NULL;
	s->next = partial[s->cache];
	if (s->next)
		s->next->prev = s;
	partial[s->cache] = s;
	s->on_list = true;
}

static void plist_del(struct slab *s)
{
	if (s->prev)
		s->prev->next = s->next;
	else
		partial[s->cache] = s->next;
	if (s->next)
		s->next->prev = s->prev;
	s->on_list = false;
}

static struct slab *slab_new(unsigned c)
{
	uint64_t p = pmm_alloc(0);
	if (!p)
		return NULL;
	struct slab *s = pmm_p2v(p);
	memset(s, 0, sizeof(*s));
	s->magic = MAGIC_SLAB;
	s->cache = (uint16_t)c;
	s->objsize = class_size[c];
	s->capacity = (uint32_t)((PAGE_SIZE - HDR) / class_size[c]);
	if (s->capacity == 0) {             /* an object bigger than a page: this cache is broken */
		(void)pmm_free(p, 0);
		return NULL;
	}
	s->bump = HDR;
	H.slab_pages++;
	plist_add(s);
	return s;
}

static void *large_alloc(size_t size)
{
	size_t need = size + HDR;
	unsigned order = 0;
	while (((size_t)PAGE_SIZE << order) < need)
		order++;
	uint64_t p = pmm_alloc(order);
	if (!p)
		return NULL;
	struct large *l = pmm_p2v(p);
	l->magic = MAGIC_LARGE;
	l->order = order;
	l->size = size;
	H.large_pages += 1ULL << order;
	return (char *)l + HDR;
}

void *kmalloc(size_t size)
{
	if (unlikely(!ready || size == 0 || size > HEAP_MAX_ALLOC)) {
		H.failures++;
		return NULL;
	}
	void *r;
	if (size > HEAP_MAX_SLAB_SIZE) {
		r = large_alloc(size);
	} else {
		unsigned c = size_class[(size + 15) >> 4];
		struct slab *s = partial[c];
		if (unlikely(!s))
			s = slab_new(c);
		if (unlikely(!s)) {
			H.failures++;
			return NULL;
		}
		if (s->freelist) {
			r = s->freelist;
			s->freelist = *(void **)r;
		} else {
			r = (char *)s + s->bump;
			s->bump += s->objsize;
		}
		if (++s->inuse == s->capacity)
			plist_del(s);               /* full: off the partial list */
	}
	if (r)
		H.allocs++;
	else
		H.failures++;
	return r;
}

void *kzalloc(size_t size)
{
	void *p = kmalloc(size);
	if (p)
		memset(p, 0, size);
	return p;
}

void kfree(void *p)
{
	if (!p)
		return;
	uintptr_t a = (uintptr_t)p;
	if (a & 15)
		kpanic("kfree: misaligned pointer %p", p);
	uintptr_t page = a & ~(uintptr_t)(PAGE_SIZE - 1);
	uint32_t magic = *(uint32_t *)page;
	H.frees++;
	if (magic == MAGIC_SLAB) {
		struct slab *s = (struct slab *)page;
		uintptr_t off = a - page;
		if (off < HDR || off >= s->bump || (off - HDR) % s->objsize || !s->inuse)
			kpanic("kfree: %p is not a live object of a %u-byte slab", p, s->objsize);
		/* A second free of the same object would put it on the freelist twice and hand one
		 * block of memory to two callers. Walk the freelist (at most one page of objects) and
		 * name it instead. */
		for (void *f = s->freelist; f; f = *(void **)f)
			if (f == p)
				kpanic("kfree: %p freed twice (slab %p, %u-byte objects)",
				       p, (void *)s, s->objsize);
		*(void **)p = s->freelist;
		s->freelist = p;
		bool was_full = !s->on_list;
		s->inuse--;
		if (was_full)
			plist_add(s);
		if (s->inuse == 0 && (s->prev || s->next)) {
			plist_del(s);               /* another partial slab exists: give this page back */
			s->magic = 0;
			H.slab_pages--;
			if (!pmm_free((uint64_t)(page - (uintptr_t)pmm_p2v(0)), 0))
				kpanic("kfree: page allocator rejected slab page %p", (void *)page);
		}
	} else if (magic == MAGIC_LARGE && a == page + HDR) {
		struct large *l = (struct large *)page;
		unsigned order = l->order;
		l->magic = 0;
		H.large_pages -= 1ULL << order;
		if (!pmm_free((uint64_t)(page - (uintptr_t)pmm_p2v(0)), order))
			kpanic("kfree: page allocator rejected block %p (double free?)", (void *)page);
	} else {
		kpanic("kfree: %p was not returned by kmalloc (or was already freed)", p);
	}
}

size_t ksize(const void *p)
{
	uintptr_t page = (uintptr_t)p & ~(uintptr_t)(PAGE_SIZE - 1);
	uint32_t magic = *(const uint32_t *)page;
	if (magic == MAGIC_SLAB)
		return ((const struct slab *)page)->objsize;
	if (magic == MAGIC_LARGE)
		return (size_t)((PAGE_SIZE << ((const struct large *)page)->order) - HDR);
	return 0;
}

void heap_get_stats(struct heap_stats *s) { *s = H; }

bool heap_check(void)
{
	for (unsigned c = 0; c < NCLASS; c++) {
		for (struct slab *s = partial[c]; s; s = s->next) {
			if (s->magic != MAGIC_SLAB || s->cache != c || s->inuse >= s->capacity || !s->on_list)
				return false;
			if (s->next && s->next->prev != s)
				return false;
		}
	}
	return true;
}
