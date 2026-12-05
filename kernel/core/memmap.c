/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Boundary-sweep normalizer: collect every start/end, sort them, and for each
 * elementary interval pick the highest-priority type covering it. O(n^2) with
 * n <= MM_MAX_RAW, no allocation, runs once at boot.
 */
#include <kernel.h>
#include "memmap.h"

const char *mem_type_name(uint32_t t)
{
	static const char *const names[MEM_TYPE_COUNT] = {
		[MEM_NONE] = "none", [MEM_USABLE] = "usable", [MEM_BOOTLOADER] = "bootloader",
		[MEM_ACPI_RECLAIM] = "acpi-reclaim", [MEM_ACPI_NVS] = "acpi-nvs",
		[MEM_EFI_RUNTIME] = "efi-runtime", [MEM_RESERVED] = "reserved",
		[MEM_BAD] = "bad", [MEM_KERNEL] = "kernel", [MEM_FRAMEBUFFER] = "framebuffer",
	};
	return t < MEM_TYPE_COUNT ? names[t] : "?";
}

struct span {
	uint64_t start, end;     /* [start, end) */
	uint32_t type;
};

bool memmap_build(struct memmap *out, const struct mm_raw *raw, size_t n)
{
	struct span spans[MM_MAX_RAW];
	uint64_t pts[2 * MM_MAX_RAW];
	size_t ns = 0, np = 0;

	memset(out, 0, sizeof(*out));
	if (n > MM_MAX_RAW)
		return false;

	for (size_t i = 0; i < n; i++) {
		if (raw[i].length == 0 || raw[i].type == MEM_NONE || raw[i].type >= MEM_TYPE_COUNT)
			continue;
		uint64_t s = raw[i].base;
		uint64_t e = s + raw[i].length;
		if (e < s)
			e = UINT64_MAX;          /* clamp wrap-around */
		if (raw[i].type == MEM_USABLE) {
			if (s > UINT64_MAX - (PAGE_SIZE - 1))
				continue;
			s = ALIGN_UP(s, PAGE_SIZE);
			e = ALIGN_DOWN(e, PAGE_SIZE);
		} else {
			s = ALIGN_DOWN(s, PAGE_SIZE);
			if (e <= UINT64_MAX - (PAGE_SIZE - 1))
				e = ALIGN_UP(e, PAGE_SIZE);
		}
		if (e <= s)
			continue;
		spans[ns++] = (struct span){ s, e, raw[i].type };
	}

	for (size_t i = 0; i < ns; i++) {
		pts[np++] = spans[i].start;
		pts[np++] = spans[i].end;
	}
	/* Insertion sort, then unique. */
	for (size_t i = 1; i < np; i++) {
		uint64_t v = pts[i];
		size_t j = i;
		while (j > 0 && pts[j - 1] > v) {
			pts[j] = pts[j - 1];
			j--;
		}
		pts[j] = v;
	}
	size_t u = 0;
	for (size_t i = 0; i < np; i++)
		if (u == 0 || pts[u - 1] != pts[i])
			pts[u++] = pts[i];

	for (size_t k = 0; k + 1 < u; k++) {
		uint64_t a = pts[k], b = pts[k + 1];
		uint32_t best = MEM_NONE;
		for (size_t i = 0; i < ns; i++)
			if (spans[i].start <= a && spans[i].end >= b && spans[i].type > best)
				best = spans[i].type;
		if (best == MEM_NONE)
			continue;
		if (out->count && out->r[out->count - 1].type == best &&
		    out->r[out->count - 1].base + out->r[out->count - 1].length == a) {
			out->r[out->count - 1].length += b - a;
		} else {
			if (out->count == MM_MAX_REGIONS)
				return false;
			out->r[out->count++] = (struct mem_region){ a, b - a, best };
		}
		out->total[best] += b - a;
	}
	return true;
}
