/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <kernel.h>
#include "memmap.h"
#include "harness.h"

static struct memmap mm;

static void no_overlap_sorted_aligned(void)
{
	for (size_t i = 0; i < mm.count; i++) {
		CHECK(mm.r[i].base % PAGE_SIZE == 0);
		CHECK(mm.r[i].length % PAGE_SIZE == 0 && mm.r[i].length > 0);
		if (i)
			CHECK(mm.r[i - 1].base + mm.r[i - 1].length <= mm.r[i].base);
		if (i)   /* adjacent regions of one type must have been merged */
			CHECK(!(mm.r[i - 1].base + mm.r[i - 1].length == mm.r[i].base &&
				mm.r[i - 1].type == mm.r[i].type));
	}
}

int main(void)
{
	/* 1. Classic BIOS shape: usable low, hole, usable high, reserved ROM. */
	struct mm_raw a[] = {
		{ 0x0, 0x9FC00, MEM_USABLE },
		{ 0x9FC00, 0x400, MEM_RESERVED },
		{ 0xF0000, 0x10000, MEM_RESERVED },
		{ 0x100000, 0x7EE0000, MEM_USABLE },
		{ 0x7FE0000, 0x20000, MEM_ACPI_RECLAIM },
		{ 0xFFFC0000, 0x40000, MEM_RESERVED },
	};
	CHECK(memmap_build(&mm, a, 6));
	no_overlap_sorted_aligned();
	/* 0x9FC00 usable shrinks inward to 0x9F000. */
	CHECK(mm.r[0].base == 0 && mm.r[0].length == 0x9F000 && mm.r[0].type == MEM_USABLE);
	CHECK(mm.r[1].base == 0x9F000 && mm.r[1].type == MEM_RESERVED);   /* grown outward */

	/* 2. Overlap resolution: reserved beats usable, kernel beats bootloader. */
	struct mm_raw b[] = {
		{ 0x100000, 0x400000, MEM_USABLE },
		{ 0x200000, 0x10000, MEM_RESERVED },
		{ 0x300000, 0x100000, MEM_BOOTLOADER },
		{ 0x300000, 0x10000, MEM_KERNEL },
	};
	CHECK(memmap_build(&mm, b, 4));
	no_overlap_sorted_aligned();
	uint64_t kernel = 0, reserved = 0, boot = 0, usable = 0;
	for (size_t i = 0; i < mm.count; i++) {
		if (mm.r[i].type == MEM_KERNEL) kernel += mm.r[i].length;
		if (mm.r[i].type == MEM_RESERVED) reserved += mm.r[i].length;
		if (mm.r[i].type == MEM_BOOTLOADER) boot += mm.r[i].length;
		if (mm.r[i].type == MEM_USABLE) usable += mm.r[i].length;
	}
	CHECK(kernel == 0x10000 && reserved == 0x10000 && boot == 0xF0000);
	CHECK(usable == 0x400000 - 0x10000 - 0x100000);
	CHECK(mm.total[MEM_USABLE] == usable);

	/* 3. Unaligned usable range that contains no whole page disappears. */
	struct mm_raw c[] = { { 0x1001, 0x800, MEM_USABLE }, { 0x5000, 0x1000, MEM_USABLE } };
	CHECK(memmap_build(&mm, c, 2));
	CHECK(mm.count == 1 && mm.r[0].base == 0x5000);

	/* 4. Merge adjacent same-type, even from separate entries. */
	struct mm_raw d[] = { { 0x1000, 0x1000, MEM_USABLE }, { 0x2000, 0x1000, MEM_USABLE } };
	CHECK(memmap_build(&mm, d, 2));
	CHECK(mm.count == 1 && mm.r[0].length == 0x2000);

	/* 5. Hostile input: wrap-around, zero length, bad type, empty. */
	struct mm_raw e[] = {
		{ UINT64_MAX - 0x1000, 0x100000, MEM_RESERVED },
		{ 0x1000, 0, MEM_USABLE },
		{ 0x2000, 0x1000, 99 },
		{ 0x3000, 0x1000, MEM_NONE },
	};
	CHECK(memmap_build(&mm, e, 4));
	CHECK(mm.count == 1);
	CHECK(memmap_build(&mm, e, 0) && mm.count == 0);

	/* 6. Limits are reported, not overrun. */
	static struct mm_raw many[MM_MAX_RAW + 1];
	CHECK(!memmap_build(&mm, many, MM_MAX_RAW + 1));
	for (size_t i = 0; i < MM_MAX_RAW; i++)     /* disjoint, non-mergeable: alternate types */
		many[i] = (struct mm_raw){ i * 0x2000, 0x1000, i % 2 ? MEM_USABLE : MEM_RESERVED };
	CHECK(memmap_build(&mm, many, MM_MAX_RAW));
	no_overlap_sorted_aligned();

	/* 7. Deterministic fuzz: invariants must hold for any input. */
	uint64_t seed = 0x1234567;
	for (int round = 0; round < 3000; round++) {
		struct mm_raw f[40];
		size_t n = 1 + (seed >> 7) % 40;
		for (size_t i = 0; i < n; i++) {
			seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
			f[i].base = (seed >> 20) % 0x1000000;
			seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
			f[i].length = (seed >> 20) % 0x400000;
			seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
			f[i].type = (seed >> 33) % MEM_TYPE_COUNT;
		}
		CHECK(memmap_build(&mm, f, n));
		uint64_t sum = 0;
		for (size_t i = 0; i < mm.count; i++)
			sum += mm.r[i].length;
		uint64_t tot = 0;
		for (int t = 0; t < MEM_TYPE_COUNT; t++)
			tot += mm.total[t];
		CHECK(sum == tot);
		for (size_t i = 0; i < mm.count; i++) {
			if (i) CHECK(mm.r[i - 1].base + mm.r[i - 1].length <= mm.r[i].base);
			CHECK(mm.r[i].base % PAGE_SIZE == 0 && mm.r[i].length % PAGE_SIZE == 0);
		}
	}
	TEST_DONE();
}
