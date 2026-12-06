/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Buddy allocator. One metadata byte per page frame:
 *   0                 tail page of a block, or a page that is not managed
 *   0x80 | order      head of a FREE block
 *   0x40 | order      head of an ALLOCATED block
 * Free blocks carry their list links in their own first 16 bytes, so the
 * only extra memory is the one-byte-per-page table. Alloc and free are
 * O(max order) with no loops over pages. No locks yet: single CPU until Milestone 3,
 * where each CPU gets a magazine in front of this allocator.
 */
#include <kernel.h>
#include "pmm.h"


#define F_FREE 0x80
#define F_USED 0x40
#define F_ORDER 0x3F

struct fnode {
	uint64_t next, prev;     /* physical addresses, 0 = none */
};

static struct {
	uintptr_t off;
	uint8_t *meta;
	uint64_t base_pfn, end_pfn;
	uint64_t head[PMM_MAX_ORDER + 1];
	uint64_t nfree[PMM_MAX_ORDER + 1];
	uint64_t managed, free_pages, meta_pages;
	bool ready;
} P;

void *pmm_p2v(uint64_t phys) { return (void *)(uintptr_t)(phys + P.off); }
bool pmm_ready(void) { return P.ready; }

static inline struct fnode *node(uint64_t phys) { return (struct fnode *)pmm_p2v(phys); }

static void list_push(unsigned order, uint64_t pfn)
{
	uint64_t phys = pfn << 12;
	struct fnode *n = node(phys);
	n->prev = 0;
	n->next = P.head[order];
	if (P.head[order])
		node(P.head[order])->prev = phys;
	P.head[order] = phys;
	P.nfree[order]++;
	P.meta[pfn - P.base_pfn] = (uint8_t)(F_FREE | order);
}

static void list_remove(unsigned order, uint64_t pfn)
{
	uint64_t phys = pfn << 12;
	struct fnode *n = node(phys);
	if (n->prev)
		node(n->prev)->next = n->next;
	else
		P.head[order] = n->next;
	if (n->next)
		node(n->next)->prev = n->prev;
	P.nfree[order]--;
	P.meta[pfn - P.base_pfn] = 0;
}

/* Put a block back, merging with free buddies as far up as possible. */
static void release(uint64_t pfn, unsigned order)
{
	P.free_pages += 1ULL << order;
	P.meta[pfn - P.base_pfn] = 0;
	while (order < PMM_MAX_ORDER) {
		uint64_t b = pfn ^ (1ULL << order);
		if (b < P.base_pfn || b >= P.end_pfn)
			break;
		if (P.meta[b - P.base_pfn] != (uint8_t)(F_FREE | order))
			break;
		list_remove(order, b);
		if (b < pfn)
			pfn = b;
		order++;
	}
	list_push(order, pfn);
}

static void add_range(uint64_t lo, uint64_t hi)   /* page-aligned, [lo, hi) */
{
	uint64_t pfn = lo >> 12, end = hi >> 12;
	while (pfn < end) {
		unsigned o = PMM_MAX_ORDER;
		unsigned al = pfn ? (unsigned)__builtin_ctzll(pfn) : PMM_MAX_ORDER;
		if (al < o) o = al;
		unsigned fit = 63 - (unsigned)__builtin_clzll(end - pfn);
		if (fit < o) o = fit;
		P.managed += 1ULL << o;
		release(pfn, o);
		pfn += 1ULL << o;
	}
}

struct clip { uint64_t lo, hi; };

bool pmm_init(const struct memmap *mm, uintptr_t phys_offset)
{
	struct clip c[MM_MAX_REGIONS];
	size_t n = 0;
	memset(&P, 0, sizeof(P));
	P.off = phys_offset;

	uint64_t min_lo = ~0ULL, max_hi = 0;
	size_t big = 0;
	for (size_t i = 0; i < mm->count; i++) {
		const struct mem_region *r = &mm->r[i];
		if (r->type != MEM_USABLE)
			continue;
		uint64_t lo = r->base < PMM_MIN_PHYS ? PMM_MIN_PHYS : r->base;
		uint64_t hi = r->base + r->length;
		if (hi > PMM_MAX_PHYS)
			hi = PMM_MAX_PHYS;
		if (lo >= hi)
			continue;
		c[n].lo = lo;
		c[n].hi = hi;
		if (lo < min_lo) min_lo = lo;
		if (hi > max_hi) max_hi = hi;
		if (hi - lo > c[big].hi - c[big].lo)
			big = n;
		n++;
	}
	if (!n)
		return false;

	P.base_pfn = min_lo >> 12;
	P.end_pfn = max_hi >> 12;
	uint64_t span = P.end_pfn - P.base_pfn;
	uint64_t mpages = (span + PAGE_SIZE - 1) / PAGE_SIZE;
	if (c[big].hi - c[big].lo < (mpages + 1) * PAGE_SIZE)
		return false;
	/* Bookkeeping table lives at the start of the biggest region. */
	P.meta = pmm_p2v(c[big].lo);
	memset(P.meta, 0, span);
	P.meta_pages = mpages;
	c[big].lo += mpages * PAGE_SIZE;

	for (size_t i = 0; i < n; i++)
		add_range(c[i].lo, c[i].hi);
	P.ready = true;
	return true;
}

uint64_t pmm_alloc(unsigned order)
{
	if (order > PMM_MAX_ORDER)
		return 0;
	unsigned o = order;
	while (o <= PMM_MAX_ORDER && !P.head[o])
		o++;
	if (o > PMM_MAX_ORDER)
		return 0;
	uint64_t pfn = P.head[o] >> 12;
	list_remove(o, pfn);
	while (o > order) {
		o--;
		list_push(o, pfn + (1ULL << o));   /* upper half goes back */
	}
	P.meta[pfn - P.base_pfn] = (uint8_t)(F_USED | order);
	P.free_pages -= 1ULL << order;
	return pfn << 12;
}

uint64_t pmm_alloc_zero(unsigned order)
{
	uint64_t p = pmm_alloc(order);
	if (p)
		memset(pmm_p2v(p), 0, PAGE_SIZE << order);
	return p;
}

bool pmm_free(uint64_t phys, unsigned order)
{
	if (order > PMM_MAX_ORDER || (phys & ((PAGE_SIZE << order) - 1)))
		return false;
	uint64_t pfn = phys >> 12;
	if (pfn < P.base_pfn || pfn >= P.end_pfn)
		return false;
	if (P.meta[pfn - P.base_pfn] != (uint8_t)(F_USED | order))
		return false;                      /* double free, wrong order, or not a block head */
	release(pfn, order);
	return true;
}

void pmm_get_stats(struct pmm_stats *s)
{
	s->managed_pages = P.managed;
	s->free_pages = P.free_pages;
	s->meta_pages = P.meta_pages;
	for (unsigned o = 0; o <= PMM_MAX_ORDER; o++)
		s->free_blocks[o] = P.nfree[o];
}

bool pmm_check(void)
{
	uint64_t pages = 0;
	for (unsigned o = 0; o <= PMM_MAX_ORDER; o++) {
		uint64_t cnt = 0, prev = 0;
		for (uint64_t p = P.head[o]; p; p = node(p)->next) {
			uint64_t pfn = p >> 12;
			if (pfn < P.base_pfn || pfn >= P.end_pfn || (pfn & ((1ULL << o) - 1)))
				return false;
			if (P.meta[pfn - P.base_pfn] != (uint8_t)(F_FREE | o))
				return false;
			if (node(p)->prev != prev)
				return false;
			prev = p;
			if (++cnt > P.managed)
				return false;              /* cycle */
		}
		if (cnt != P.nfree[o])
			return false;
		pages += cnt << o;
	}
	return pages == P.free_pages;
}
