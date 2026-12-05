/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <stdlib.h>
#include <kernel.h>
#include "../kernel/mm/pmm.h"
#include "../kernel/mm/vmm.h"
#include "harness.h"

#define ARENA (48 * MIB)
static struct memmap mm;

int main(void)
{
	uint8_t *arena = aligned_alloc(4096, ARENA);
	struct mm_raw raw[] = {
		{ 0x0, 0x9F000, MEM_USABLE },
		{ 0x100000, 47 * MIB, MEM_USABLE },
		{ 0x200000, 0x30000, MEM_KERNEL },
		{ 0xFD000000, 0x400000, MEM_FRAMEBUFFER },
		{ 0x1C0000000ULL, 0x40000000, MEM_USABLE },   /* 7..8 GiB: pushes the map above 4 GiB */
	};
	CHECK(memmap_build(&mm, raw, 5));
	/* Only the arena-backed part may be managed by pmm in this host test. */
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

	struct pmm_stats before, after;
	pmm_get_stats(&before);
	vmm_set_nx(true);
	struct kimage ki = { 0x200000, 0x210000, 0x210000, 0x218000, 0x218000, 0x230000 };
	struct vmm_space sp;
	uint64_t top = 0;
	CHECK(vmm_build_kernel_space(&sp, &mm, &ki, &top));
	pmm_get_stats(&after);
	printf("  mapped up to %llu GiB using %llu table pages\n", (unsigned long long)(top / GIB),
	       (unsigned long long)(before.free_pages - after.free_pages));
	CHECK(top == 8 * GIB);
	CHECK(before.free_pages - after.free_pages < 40);

	uint64_t pa, fl;
	CHECK(!vmm_translate(&sp, 0, &pa, &fl));              /* null page unmapped */
	CHECK(!vmm_translate(&sp, 0xFFF, &pa, &fl));
	CHECK(vmm_translate(&sp, 0x1000, &pa, &fl) && pa == 0x1000 && (fl & VM_W) && (fl & VM_NX));

	/* W^X over the kernel image. */
	for (uint64_t a = ki.start; a < ki.end; a += PAGE_SIZE) {
		CHECK(vmm_translate(&sp, a, &pa, &fl) && pa == a);
		bool w = fl & VM_W, x = !(fl & VM_NX);
		CHECK(!(w && x));
		if (a < ki.text_end) CHECK(x && !w);
		else if (a < ki.rodata_end) CHECK(!x && !w);
		else CHECK(!x && w);
	}
	/* Identity everywhere in RAM, offsets preserved, nothing executable outside the text. */
	for (uint64_t a = 5 * MIB + 123; a < 8 * GIB; a += 37 * MIB + 4097) {
		CHECK(vmm_translate(&sp, a, &pa, &fl) && pa == a);
		CHECK((fl & VM_NX) && (fl & VM_W));
	}
	/* RAM is cached; unknown holes (MMIO) are uncached; the framebuffer range counts as known. */
	CHECK(vmm_translate(&sp, 0x2000000, &pa, &fl) && !(fl & VM_PCD));
	CHECK(vmm_translate(&sp, 0xFEE00000, &pa, &fl) && (fl & VM_PCD) && (fl & VM_PWT));
	CHECK(vmm_translate(&sp, 0xFD100000, &pa, &fl) && !(fl & VM_PCD));
	CHECK(!vmm_translate(&sp, 8 * GIB, &pa, &fl));

	/* Table discovery: finds exactly the pages the builder allocated, each once. */
	{
		uint64_t list[64];
		size_t cnt = vmm_collect_tables(sp.pml4, list, 64);
		CHECK(cnt == before.free_pages - after.free_pages);
		for (size_t i = 0; i < cnt; i++)
			for (size_t j = i + 1; j < cnt; j++)
				CHECK(list[i] != list[j]);
		CHECK(vmm_collect_tables(sp.pml4, list, 5) == (size_t)-1);
	}

	/* map / unmap discipline. */
	CHECK(!vmm_map(&sp, 0x300000, 0x300000, VM_P));       /* already mapped */
	CHECK(vmm_unmap(&sp, 0x300000));
	CHECK(!vmm_translate(&sp, 0x300000, &pa, &fl));
	CHECK(!vmm_unmap(&sp, 0x300000));
	CHECK(vmm_map(&sp, 0x300000, 0x400000, VM_P | VM_W | VM_U));
	CHECK(vmm_translate(&sp, 0x300ABC, &pa, &fl) && pa == 0x400ABC && (fl & VM_U));
	CHECK(!vmm_map(&sp, 0x301001, 0x400000, VM_P));       /* misaligned */
	CHECK(!vmm_map(&sp, 0x1000000, 0x1000000, VM_P));     /* inside a 2 MiB page: refused, not split silently */
	CHECK(!vmm_unmap(&sp, 0x1000000));
	CHECK(!vmm_map(&sp, 1ULL << 47, 0x1000, VM_P));       /* non-canonical */

	/* A CPU without NX must never see bit 63. */
	vmm_set_nx(false);
	struct vmm_space sp2;
	CHECK(vmm_new_space(&sp2));
	CHECK(vmm_map(&sp2, 0x1000, 0x1000, VM_P | VM_W | VM_NX));
	CHECK(vmm_translate(&sp2, 0x1000, &pa, &fl) && !(fl & VM_NX));
	free(arena);
	TEST_DONE();
}
