/* SPDX-License-Identifier: Apache-2.0 */
#ifndef MEMMAP_H
#define MEMMAP_H
#include <emberix/types.h>

/* Ordered by priority: when sources overlap, the higher value wins. */
enum mem_type {
	MEM_NONE = 0,
	MEM_USABLE,
	MEM_BOOTLOADER,      /* loader data, reclaimable once boot info is consumed */
	MEM_ACPI_RECLAIM,
	MEM_ACPI_NVS,
	MEM_EFI_RUNTIME,
	MEM_RESERVED,
	MEM_BAD,
	MEM_KERNEL,
	MEM_FRAMEBUFFER,
	MEM_TYPE_COUNT
};

#define MM_MAX_RAW     320
#define MM_MAX_REGIONS 320

struct mm_raw {
	uint64_t base;
	uint64_t length;
	uint32_t type;       /* enum mem_type */
};

struct mem_region {
	uint64_t base;
	uint64_t length;
	uint32_t type;
};

struct memmap {
	struct mem_region r[MM_MAX_REGIONS];
	size_t count;
	uint64_t total[MEM_TYPE_COUNT];   /* bytes per type */
};

const char *mem_type_name(uint32_t t);

/*
 * Turn overlapping, unsorted, possibly unaligned firmware entries into a sorted,
 * non-overlapping, page-aligned map with adjacent equal regions merged.
 * USABLE shrinks inward to whole pages; everything else grows outward.
 * Returns false (and leaves *out partially filled) if the input or output is too large.
 */
bool memmap_build(struct memmap *out, const struct mm_raw *raw, size_t n);

#endif
