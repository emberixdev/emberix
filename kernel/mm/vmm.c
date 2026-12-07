/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pmm.h"
#include "vmm.h"

#define ADDR_MASK 0x000FFFFFFFFFF000ULL

static uint64_t nx_bit = VM_NX;
static const struct vmm_space *kernel_space;

void vmm_set_kernel_space(const struct vmm_space *s) { kernel_space = s; }
const struct vmm_space *vmm_kernel_space(void) { return kernel_space; }

void vmm_set_nx(bool supported) { nx_bit = supported ? VM_NX : 0; }

static inline uint64_t *tbl(uint64_t phys) { return (uint64_t *)pmm_p2v(phys); }
static inline unsigned ix(uint64_t va, unsigned shift) { return (unsigned)((va >> shift) & 511); }
static inline uint64_t leaf_flags(uint64_t f) { return (f & VM_FLAG_MASK & ~VM_NX) | (f & nx_bit); }

bool vmm_new_space(struct vmm_space *s)
{
	s->pml4 = pmm_alloc_zero(0);
	return s->pml4 != 0;
}

/* Child table of t[i], created if missing. Returns 0 if the slot is a huge page or memory ran out. */
static uint64_t child(uint64_t table, unsigned i, bool user, bool create)
{
	uint64_t e = tbl(table)[i];
	if (e & VM_P) {
		if (e & VM_PS)
			return 0;              /* a huge page cannot be split here */
		/* An existing table must still be reachable from ring 3, or a user page under it
		 * would be present but denied on the walk down. The leaves keep their own U bit,
		 * so this does not expose a kernel page. */
		if (user && !(e & VM_U))
			tbl(table)[i] = e | VM_U;
		return e & ADDR_MASK;
	}
	if (!create)
		return 0;
	uint64_t p = pmm_alloc_zero(0);
	if (!p)
		return 0;
	tbl(table)[i] = p | VM_P | VM_W | (user ? VM_U : 0);
	return p;
}

static bool canonical_low(uint64_t va) { return va < (1ULL << 47); }

bool vmm_clone_kernel_mapping(struct vmm_space *s)
{
	const struct vmm_space *k = kernel_space;
	if (!k || !s->pml4)
		return false;
	uint64_t *kpml4 = tbl(k->pml4);
	uint64_t *npml4 = tbl(s->pml4);
	memcpy(npml4, kpml4, PAGE_SIZE);
	uint64_t e = npml4[0];
	if (!(e & VM_P))
		return true;
	uint64_t mine = pmm_alloc_zero(0);
	if (!mine)
		return false;
	memcpy(tbl(mine), tbl(e & ADDR_MASK), PAGE_SIZE);
	npml4[0] = (e & ~ADDR_MASK) | mine;
	return true;
}

bool vmm_map(struct vmm_space *s, uint64_t va, uint64_t pa, uint64_t flags)
{
	if ((va | pa) & (PAGE_SIZE - 1) || !canonical_low(va) || (pa & ~ADDR_MASK))
		return false;
	bool u = flags & VM_U;
	uint64_t pdpt = child(s->pml4, ix(va, 39), u, true);
	if (!pdpt) return false;
	uint64_t pd = child(pdpt, ix(va, 30), u, true);
	if (!pd) return false;
	uint64_t pt = child(pd, ix(va, 21), u, true);
	if (!pt) return false;
	uint64_t *e = &tbl(pt)[ix(va, 12)];
	if (*e & VM_P)
		return false;                      /* remap must unmap first: no silent replacement */
	*e = pa | leaf_flags(flags) | VM_P;
	return true;
}

/* Child table of t[i], copied first if it is one this space shares with another.
 *
 * A Cup's space starts as a copy of the kernel's PML4 and of its slot-0 PDPT, but the tables
 * below that are the kernel's own. Mapping a page under them would write a user leaf into the
 * kernel's tables - so every level on the way down is copied here before it is changed. That is
 * what makes it possible to put a 32-bit program's pages in the low 4 GiB, where the kernel's
 * identity map lives: the walk copies what it needs and the kernel's tables are never touched. */
static uint64_t child_private(uint64_t table, unsigned i, bool user)
{
	uint64_t e = tbl(table)[i];
	uint64_t p = 0;
	if (e & VM_P) {
		if (e & VM_PS) {
			/* A 2 MiB page has to be split before a 4 KiB page can sit inside it: the
			 * private copy of the table is made first, so the split happens in the Cup's
			 * copy and the kernel's huge page is left exactly as it was. */
			uint64_t base = e & ADDR_MASK;
			uint64_t fl = e & VM_FLAG_MASK & ~VM_PS;
			uint64_t pt = pmm_alloc_zero(0);
			if (!pt)
				return 0;
			for (unsigned k = 0; k < 512; k++)
				tbl(pt)[k] = (base + (uint64_t)k * PAGE_SIZE) | fl | VM_P;
			tbl(table)[i] = pt | VM_P | VM_W | (user ? VM_U : 0);
			return pt;
		}
		p = pmm_alloc_zero(0);
		if (!p)
			return 0;
		memcpy(tbl(p), tbl(e & ADDR_MASK), PAGE_SIZE);
		tbl(table)[i] = (e & ~ADDR_MASK) | p;
		e = tbl(table)[i];
	} else {
		p = pmm_alloc_zero(0);
		if (!p)
			return 0;
		tbl(table)[i] = p | VM_P | VM_W | (user ? VM_U : 0);
		return p;
	}
	if (user && !(e & VM_U))
		tbl(table)[i] = e | VM_U;
	return p;
}

/* Map a page into a space without writing into a table that space shares with another. */
bool vmm_map_private(struct vmm_space *s, uint64_t va, uint64_t pa, uint64_t flags)
{
	if ((va | pa) & (PAGE_SIZE - 1) || !canonical_low(va) || (pa & ~ADDR_MASK))
		return false;
	bool u = flags & VM_U;
	uint64_t pdpt = child_private(s->pml4, ix(va, 39), u);
	if (!pdpt)
		return false;
	uint64_t pd = child_private(pdpt, ix(va, 30), u);
	if (!pd)
		return false;
	uint64_t pt = child_private(pd, ix(va, 21), u);
	if (!pt)
		return false;
	/* The leaf is replaced, not refused: what sits under a Cup's low address is the kernel's
	 * identity map, and a 32-bit program's page is exactly the page that takes its place in
	 * this Cup's copy of the tables. The kernel's own tables still hold the identity entry. */
	tbl(pt)[ix(va, 12)] = pa | leaf_flags(flags) | VM_P;
	return true;
}

bool vmm_map_huge(struct vmm_space *s, uint64_t va, uint64_t pa, uint64_t flags)
{
	if ((va | pa) & (HUGE_SIZE - 1) || !canonical_low(va) || (pa & ~ADDR_MASK))
		return false;
	bool u = flags & VM_U;
	uint64_t pdpt = child(s->pml4, ix(va, 39), u, true);
	if (!pdpt) return false;
	uint64_t pd = child(pdpt, ix(va, 30), u, true);
	if (!pd) return false;
	uint64_t *e = &tbl(pd)[ix(va, 21)];
	if (*e & VM_P)
		return false;
	*e = pa | leaf_flags(flags) | VM_P | VM_PS;
	return true;
}

void *vmm_window(const struct vmm_space *s, uint64_t va, size_t *avail)
{
	uint64_t pa = 0, fl = 0;
	if (!s || !vmm_translate(s, va, &pa, &fl))
		return NULL;
	if (avail)
		*avail = (size_t)(PAGE_SIZE - (va & (PAGE_SIZE - 1)));
	return pmm_p2v(pa);
}

bool vmm_unmap(struct vmm_space *s, uint64_t va)
{
	if ((va & (PAGE_SIZE - 1)) || !canonical_low(va))
		return false;
	uint64_t pdpt = child(s->pml4, ix(va, 39), false, false);
	if (!pdpt) return false;
	uint64_t pd = child(pdpt, ix(va, 30), false, false);
	if (!pd) return false;
	uint64_t pt = child(pd, ix(va, 21), false, false);
	if (!pt) return false;
	uint64_t *e = &tbl(pt)[ix(va, 12)];
	if (!(*e & VM_P))
		return false;
	*e = 0;
	return true;
}

bool vmm_translate(const struct vmm_space *s, uint64_t va, uint64_t *pa, uint64_t *flags)
{
	if (!canonical_low(va))
		return false;
	uint64_t e = tbl(s->pml4)[ix(va, 39)];
	if (!(e & VM_P)) return false;
	e = tbl(e & ADDR_MASK)[ix(va, 30)];
	if (!(e & VM_P)) return false;
	if (e & VM_PS) {                          /* 1 GiB page (not created by us, but legal) */
		*pa = (e & ADDR_MASK & ~((1ULL << 30) - 1)) | (va & ((1ULL << 30) - 1));
		*flags = e & VM_FLAG_MASK;
		return true;
	}
	e = tbl(e & ADDR_MASK)[ix(va, 21)];
	if (!(e & VM_P)) return false;
	if (e & VM_PS) {
		*pa = (e & ADDR_MASK & ~(HUGE_SIZE - 1)) | (va & (HUGE_SIZE - 1));
		*flags = e & VM_FLAG_MASK;
		return true;
	}
	e = tbl(e & ADDR_MASK)[ix(va, 12)];
	if (!(e & VM_P)) return false;
	*pa = (e & ADDR_MASK) | (va & (PAGE_SIZE - 1));
	*flags = e & VM_FLAG_MASK;
	return true;
}

extern char __pexec_start[] __attribute__((weak)), __pexec_end[] __attribute__((weak));

static uint64_t kernel_page_flags(uint64_t pa, const struct kimage *k)
{
	if (__pexec_start && pa >= (uint64_t)(uintptr_t)__pexec_start &&
	    pa < (uint64_t)(uintptr_t)__pexec_end)
		return VM_P | VM_W;                           /* R W X: the Win32 program arena */
	if (pa >= k->start && pa < k->text_end)
		return VM_P;                                  /* R X */
	if (pa >= k->rodata_start && pa < k->rodata_end)
		return VM_P | VM_NX;                          /* R   */
	return VM_P | VM_W | VM_NX;                       /* R W */
}

bool vmm_build_kernel_space(struct vmm_space *s, const struct memmap *mm, const struct kimage *k,
			    uint64_t *mapped_top)
{
	uint64_t top = 4 * GIB;
	for (size_t i = 0; i < mm->count; i++) {
		const struct mem_region *r = &mm->r[i];
		if (r->type == MEM_NONE)
			continue;
		uint64_t end = r->base + r->length;
		if (end > top && end <= 64 * GIB)
			top = end;
	}
	top = ALIGN_UP(top, HUGE_SIZE);
	if (!vmm_new_space(s))
		return false;

	size_t ri = 0;
	for (uint64_t c = 0; c < top; c += HUGE_SIZE) {
		if (c < 2 * HUGE_SIZE) {
			for (uint64_t pa = c; pa < c + HUGE_SIZE; pa += PAGE_SIZE) {
				if (pa == 0)
					continue;                 /* null-pointer guard */
				if (!vmm_map(s, pa, pa, kernel_page_flags(pa, k)))
					return false;
			}
			continue;
		}
		while (ri < mm->count && mm->r[ri].base + mm->r[ri].length <= c)
			ri++;
		bool known = ri < mm->count && mm->r[ri].base < c + HUGE_SIZE;
		uint64_t f = VM_P | VM_W | VM_NX | (known ? 0 : (VM_PCD | VM_PWT));
		if (!vmm_map_huge(s, c, c, f))
			return false;
	}
	*mapped_top = top;
	return true;
}

size_t vmm_collect_tables(uint64_t root, uint64_t *out, size_t max)
{
	size_t n = 0;
	if (max < 1)
		return (size_t)-1;
	out[n++] = root & ADDR_MASK;
	const uint64_t *l4 = tbl(root & ADDR_MASK);
	for (unsigned a = 0; a < 512; a++) {
		if (!(l4[a] & VM_P))
			continue;
		if (n >= max)
			return (size_t)-1;
		uint64_t p3 = l4[a] & ADDR_MASK;
		out[n++] = p3;
		const uint64_t *l3 = tbl(p3);
		for (unsigned b = 0; b < 512; b++) {
			if (!(l3[b] & VM_P) || (l3[b] & VM_PS))
				continue;
			if (n >= max)
				return (size_t)-1;
			uint64_t p2 = l3[b] & ADDR_MASK;
			out[n++] = p2;
			const uint64_t *l2 = tbl(p2);
			for (unsigned c = 0; c < 512; c++) {
				if (!(l2[c] & VM_P) || (l2[c] & VM_PS))
					continue;
				if (n >= max)
					return (size_t)-1;
				out[n++] = l2[c] & ADDR_MASK;
			}
		}
	}
	return n;
}
