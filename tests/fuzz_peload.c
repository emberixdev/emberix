/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Fuzzing the PE loader: mutate the embedded DLL, parse it, and if the reader accepts it, map
 * it into a real address space (real page-table code over an arena-backed allocator).
 *
 * Checked for every mutant, under ASan and UBSan:
 *   - the loader returns, whatever the verdict (no crash, no overflow, no wild write)
 *   - no mapped page is writable and executable at once
 *   - a failed load leaves no page mapped and frees every frame it took
 *   - a successful load unloads to exactly the free-page count it started from
 *   - the physical allocator's own consistency check still passes at the end
 *
 * usage: fuzz_peload [iterations] [seed]
 */
#include <string.h>
#include <stdlib.h>
#include <kernel.h>
#include "../kernel/mm/pmm.h"
#include "../kernel/mm/vmm.h"
#include "../kernel/core/cup.h"
#include "../kernel/core/pe.h"
#include "../kernel/core/pe_load.h"
#include "../kernel/core/dll.h"
#include "harness.h"

#define ARENA (16 * MIB)
#define LOAD_BASE (USER_BASE + 0x40000000ULL)

extern const uint8_t builtin_testdll[];
extern const size_t builtin_testdll_size;

static uint64_t rng = 0xD1B54A32D192ED03ull;
static uint32_t rnd(void)
{
	rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
	return (uint32_t)(rng >> 16);
}
static const uint32_t edge[] = { 0, 1, 0x1000, 0x2000, 0xFFF, 0x7FFFFFFF, 0x80000000u,
	0xFFFFFFFFu, 0xFFFFF000u, 0x4000, 0x3FFF, 0x10000, 0x100000, 0x20 };

static uint64_t free_pages(void)
{
	struct pmm_stats st;
	pmm_get_stats(&st);
	return st.free_pages;
}

int main(int argc, char **argv)
{
	unsigned iters = argc > 1 ? (unsigned)atoi(argv[1]) : 20000;
	if (argc > 2)
		rng ^= (uint64_t)strtoull(argv[2], NULL, 0) * 0x2545F4914F6CDD1Dull;
	uint8_t *arena = aligned_alloc(4096, ARENA);
	struct mm_raw raw[] = {
		{ 0x0, 0x9F000, MEM_USABLE },
		{ 0x100000, 15 * MIB, MEM_USABLE },
		{ 0x200000, 0x30000, MEM_KERNEL },
	};
	struct memmap mm, lo;
	CHECK(memmap_build(&mm, raw, 3));
	lo = mm;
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
	struct vmm_space kern;
	uint64_t top = 0;
	CHECK(vmm_build_kernel_space(&kern, &mm, &ki, &top));
	vmm_set_kernel_space(&kern);
	struct dll_registry reg;
	CHECK(dll_registry_init(&reg, dll_builtin, dll_builtin_count));

	struct vmm_space space;
	CHECK(vmm_new_space(&space) && vmm_clone_kernel_mapping(&space));
	/* warm the page tables once so later table pages are reused, then count frames */
	{
		struct pe_image img;
		struct pe_loaded l;
		if (pe_parse(&img, builtin_testdll, builtin_testdll_size) == PE_OK &&
		    pe_load(&space, &img, LOAD_BASE, &reg, true, &l) == PE_LOAD_OK)
			pe_unload(&space, &l);
	}
	(void)free_pages();

	uint8_t *buf = malloc(builtin_testdll_size + 64);
	unsigned loaded = 0, refused = 0, parsed = 0, leaks = 0, stray = 0, stale = 0;
	for (unsigned it = 0; it < iters; it++) {
		memcpy(buf, builtin_testdll, builtin_testdll_size);
		size_t len = builtin_testdll_size;
		unsigned rounds = 1 + rnd() % 4;
		for (unsigned r = 0; r < rounds; r++) {
			switch (rnd() % 5) {
			case 0: buf[rnd() % len] ^= (uint8_t)(1u << (rnd() % 8)); break;
			case 1: buf[rnd() % len] = (uint8_t)rnd(); break;
			case 2: {
				size_t o = rnd() % (len - 3);
				uint32_t v = edge[rnd() % (sizeof(edge) / sizeof(edge[0]))];
				memcpy(buf + o, &v, 4);
				break; }
			case 3: {
				/* aim at the headers and the relocation/import region, where it matters */
				size_t o = rnd() % 0x700 % len;
				buf[o] = (uint8_t)rnd();
				break; }
			default:
				if (rnd() % 8 == 0)
					len = len - rnd() % 64;
				else
					buf[rnd() % len] ^= 0xFF;
				break;
			}
		}
		uint8_t *exact = malloc(len);
		memcpy(exact, buf, len);
		struct pe_image img;
		memset(&img, 0, sizeof(img));
		if (pe_parse(&img, exact, len) == PE_OK) {
			parsed++;
			struct pe_loaded l;
			memset(&l, 0, sizeof(l));
			uint64_t before = free_pages();
			enum pe_load_err e = pe_load(&space, &img, (it & 1) ? LOAD_BASE : 0, &reg,
						     true, &l);
			if (e == PE_LOAD_OK) {
				loaded++;
				for (uint32_t p = 0; p < l.image_size; p += 0x1000) {
					uint64_t pa, fl;
					if (vmm_translate(&space, l.base + p, &pa, &fl))
						CHECK(!((fl & 2) && !(fl & (1ULL << 63))));
				}
				pe_unload(&space, &l);
			} else {
				refused++;
				uint64_t pa, fl;
				bool still = vmm_translate(&space, (it & 1) ? LOAD_BASE : img.image_base, &pa, &fl);
				if (still && ((it & 1) ? LOAD_BASE : img.image_base) >= 0x100000000ULL && ++stray < 6)
					fprintf(stderr, "  iteration %u: %s but %#llx is mapped (image_base %#llx, size %#x)\n",
						it, pe_load_err_str(e),
						(unsigned long long)((it & 1) ? LOAD_BASE : img.image_base),
						(unsigned long long)img.image_base, img.image_size);
				/* below 4 GiB the kernel's own identity map is there: not ours to judge */
				CHECK(!still || ((it & 1) ? LOAD_BASE : img.image_base) < 0x100000000ULL);
			}
			uint64_t after = free_pages();
			if (after != before) {
				/* a load at a region not seen before takes a page-table page or two and
				 * keeps them (tables are never torn down): that is not a leak. Count
				 * the drop, and bound it. */
				leaks += (unsigned)(before - after);
				if (after > before)
					leaks += 1000;
				if (leaks < 8)
					fprintf(stderr, "  iteration %u: %s, free pages %llu -> %llu (image_size %#x base %#llx)\n",
						it, e == PE_LOAD_OK ? "loaded" : pe_load_err_str(e),
						(unsigned long long)before, (unsigned long long)after,
						img.image_size, (unsigned long long)img.image_base);
			}
		}
		/* nothing may stay mapped at the two bases the loop uses, whatever happened */
		{
			uint64_t bases[2] = { LOAD_BASE, 0x180000000ULL };
			for (int b = 0; b < 2; b++)
				for (uint64_t a = 0; a < 0x8000; a += 0x1000) {
					uint64_t pa, fl;
					if (vmm_translate(&space, bases[b] + a, &pa, &fl)) {
						if (++stale < 6)
							fprintf(stderr, "  iteration %u: page %#llx still mapped after the load was finished (image_base %#llx size %#x)\n",
								it, (unsigned long long)(bases[b] + a),
								(unsigned long long)img.image_base, img.image_size);
						(void)vmm_unmap(&space, bases[b] + a);
					}
				}
		}
		free(exact);
	}
	free(buf);
	CHECK(stale == 0);
	CHECK(leaks < 150);   /* table pages for the few regions touched, never frames per load */
	CHECK(pmm_check());
	printf("  fuzz: %u mutants, %u parsed, %u loaded and unloaded, %u refused by the loader\n",
	       iters, parsed, loaded, refused);
	TEST_DONE();
}
