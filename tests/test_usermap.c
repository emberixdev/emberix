/* SPDX-License-Identifier: Apache-2.0
 *
 * The walk from the top of a Cup's page tables down to a user page.
 *
 * 0.4.3-m4 entered ring 3 and faulted on the first instruction fetch: #PF error 0x15, so the
 * page was present and the access was a user access, but the walk was refused. The user page
 * itself was mapped U and executable; the PML4 entry it hung off was the one the kernel's
 * identity map uses, and that entry kept U=0, so ring 3 could never reach anything under it.
 *
 * This suite builds a kernel space the way boot does (with memory above 4 GiB, so the
 * identity map is larger than the old user base), clones it the way a Cup does, maps a user
 * page and then walks all four levels asserting present and U on every one, and that the leaf
 * is executable. It also pins the two properties the fix depends on: the kernel's own space
 * never gains the user page, and a kernel page stays unreachable from ring 3 even though the
 * levels above it are U.
 */
#include <string.h>
#include <stdlib.h>
#include <kernel.h>
#include "../kernel/mm/pmm.h"
#include "../kernel/mm/vmm.h"
#include "../kernel/core/cup.h"      /* USER_BASE, USER_STACK_TOP */
#include "harness.h"

#define ADDR_MASK 0x000FFFFFFFFFF000ULL

#define ARENA (48 * MIB)

static uint64_t *table_of(uint64_t phys) { return (uint64_t *)pmm_p2v(phys); }

struct walk {
	int ok;                    /* the leaf is present */
	uint64_t e4, e3, e2, e1;   /* PML4, PDPT, PD, PT entries, no huge pages expected */
};

static struct walk walk4(const struct vmm_space *s, uint64_t va)
{
	struct walk w = {0};
	uint64_t *l = table_of(s->pml4);
	w.e4 = l[(va >> 39) & 511];
	if (!(w.e4 & VM_P) || (w.e4 & VM_PS))
		return w;
	l = table_of(w.e4 & ADDR_MASK);
	w.e3 = l[(va >> 30) & 511];
	if (!(w.e3 & VM_P) || (w.e3 & VM_PS))
		return w;
	l = table_of(w.e3 & ADDR_MASK);
	w.e2 = l[(va >> 21) & 511];
	if (!(w.e2 & VM_P) || (w.e2 & VM_PS))
		return w;
	l = table_of(w.e2 & ADDR_MASK);
	w.e1 = l[(va >> 12) & 511];
	w.ok = (w.e1 & VM_P) != 0;
	return w;
}

int main(void)
{
	uint8_t *arena = aligned_alloc(4096, ARENA);
	struct mm_raw raw[] = {
		{ 0x0, 0x9F000, MEM_USABLE },
		{ 0x100000, 47 * MIB, MEM_USABLE },
		{ 0x200000, 0x30000, MEM_KERNEL },
		{ 0xFD000000, 0x400000, MEM_FRAMEBUFFER },
		{ 0x1C0000000ULL, 0x40000000, MEM_USABLE },   /* 7..8 GiB: identity map above 4 GiB */
	};
	struct memmap mm;
	CHECK(memmap_build(&mm, raw, 5));
	struct memmap lo = mm;
	size_t k = 0;
	for (size_t i = 0; i < lo.count; i++)
		if (lo.r[i].base < ARENA && lo.r[i].type == MEM_USABLE) {
			if (lo.r[i].base + lo.r[i].length > ARENA)
				lo.r[i].length = ARENA - lo.r[i].base;
			lo.r[k++] = lo.r[i];
		}
	lo.count = k;
	CHECK(pmm_init(&lo, (uintptr_t)arena));
	vmm_set_nx(true);

	struct kimage ki = { 0x200000, 0x210000, 0x210000, 0x218000, 0x218000, 0x230000 };
	struct vmm_space kern, cup;
	uint64_t top = 0;
	CHECK(vmm_build_kernel_space(&kern, &mm, &ki, &top));
	vmm_set_kernel_space(&kern);
	CHECK(top >= 8 * GIB);

	/* The user base must sit outside anything the identity map can reach (it caps at 64 GiB)
	 * and in a PML4 slot of its own, so its U bit is never the identity map's U bit. */
	CHECK(USER_BASE >= 64 * GIB);
	CHECK(((USER_BASE >> 39) & 511) == 1);
	CHECK(USER_STACK_TOP > USER_BASE);

	uint64_t pa = 0, fl = 0;
	CHECK(!vmm_translate(&kern, USER_BASE, &pa, &fl));

	/* A Cup's space: the kernel mapping plus its own upper levels. */
	CHECK(vmm_new_space(&cup));
	CHECK(vmm_clone_kernel_mapping(&cup));
	CHECK(cup.pml4 != kern.pml4);
	CHECK(!vmm_translate(&cup, USER_BASE, &pa, &fl));

	/* The kernel mapping still works in the Cup, and stays out of reach of ring 3. */
	struct walk kw = walk4(&cup, 0x100000);
	CHECK(kw.ok);
	CHECK((kw.e1 & VM_U) == 0);

	/* The user page: present, U at every level, executable. */
	uint64_t frame = pmm_alloc_zero(0);
	CHECK(frame != 0);
	uint64_t uva = USER_BASE + 0x210;
	CHECK(vmm_map(&cup, uva & ~(PAGE_SIZE - 1), frame, VM_P | VM_U));
	struct walk w = walk4(&cup, uva);
	CHECK(w.ok);
	CHECK(w.e4 & VM_U);
	CHECK(w.e3 & VM_U);
	CHECK(w.e2 & VM_U);
	CHECK(w.e1 & VM_U);
	CHECK((w.e1 & VM_NX) == 0);                        /* fetch allowed */
	CHECK(vmm_translate(&cup, uva, &pa, &fl));
	CHECK(pa == frame + (uva & (PAGE_SIZE - 1)));
	CHECK((fl & VM_U) && !(fl & VM_NX));

	/* Nothing leaked into the kernel's own space. */
	CHECK(!vmm_translate(&kern, USER_BASE, &pa, &fl));

	/* A second Cup maps the same address to its own frame. */
	struct vmm_space cup2;
	CHECK(vmm_new_space(&cup2));
	CHECK(vmm_clone_kernel_mapping(&cup2));
	uint64_t frame2 = pmm_alloc_zero(0);
	CHECK(frame2 != 0 && frame2 != frame);
	CHECK(vmm_map(&cup2, uva & ~(PAGE_SIZE - 1), frame2, VM_P | VM_U));
	uint64_t pa2 = 0, fl2 = 0;
	CHECK(vmm_translate(&cup, uva, &pa, &fl) && pa == frame + (uva & (PAGE_SIZE - 1)));
	CHECK(vmm_translate(&cup2, uva, &pa2, &fl2) && pa2 == frame2 + (uva & (PAGE_SIZE - 1)));
	CHECK(!vmm_translate(&kern, USER_BASE, &pa, &fl));

	/* A kernel-only page inside the Cup keeps its leaf U=0: the levels above it are U, so the
	 * leaf is the only thing standing between ring 3 and that page. */
	uint64_t kpage = pmm_alloc_zero(0);
	CHECK(kpage != 0);
	CHECK(vmm_map(&cup, USER_BASE + 0x1000, kpage, VM_P | VM_W | VM_NX));
	struct walk kw2 = walk4(&cup, USER_BASE + 0x1000);
	CHECK(kw2.ok);
	CHECK(kw2.e4 & VM_U);
	CHECK((kw2.e1 & VM_U) == 0);

	TEST_DONE();
}
