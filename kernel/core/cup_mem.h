/* SPDX-License-Identifier: Apache-2.0
 *
 * The rule for a pointer that arrives from a Cup, in one place so the host test can check it.
 *
 * Every pointer a program passes to a Spark call is checked against the ranges the loader
 * mapped for that Cup. Two things matter and both were wrong or missing before 0.4.4:
 *   - a write must land in a range that is writable in the page tables. The text is mapped
 *     U and executable but not writable, so a copy-out into it has to be refused here: ring 0
 *     would happily write it, which would let a program patch its own code.
 *   - a zero-length buffer is a no-op, not a violation. Rejecting it turned a legal empty
 *     write into PROHIBITED.
 */
#ifndef CORE_CUP_MEM_H
#define CORE_CUP_MEM_H
#include <emberix/types.h>
#include "../mm/vmm.h"

/*
 * A Cup's heap, living in the Cup's own address space.
 *
 * The blocks are the program's pages; the bookkeeping is a page the program can read but not
 * write, so a program that runs off the end of a block cannot rewrite the table that describes
 * its neighbours. The kernel reaches both through the kernel's window on the frame, which is why
 * a read-only leaf is no obstacle to the allocator itself.
 */
#define CUP_HEAP_PAGES      32                       /* 128 KiB of blocks */
#define CUP_HEAP_MAX_BLOCKS 96
#define CUP_HEAP_MAGIC      0x48454150u              /* "HEAP" */
#define CUP_HEAP_BLOCK_MAGIC 0x424C4B21u             /* "BLK!" */

/*
 * The Win32 gate's entry page, in the program's own space.
 *
 * One fixed-stride slot per import, read-only and executable: the gate takes the call number from
 * the RIP the syscall came from, so what it acts on is the code the kernel wrote, not a register
 * the program controls. Three pages hold 192 slots; an image that imports more gate bindings than
 * that refuses to load rather than falling back to something unchecked.
 */
#define CUP_GATE_SLOTS  192
#define CUP_GATE_STRIDE 64
/* Where a 32-bit Cup's gate page goes: below 4 GiB, clear of the image at 0x400000. */
#define CUP_GATE32_VA 0x70000000ULL

struct cup_heap_block {
	uint32_t off;              /* offset from the heap's base */
	uint32_t size;             /* usable bytes */
	uint32_t used;             /* 1 while allocated */
	uint32_t magic;
};

struct cup_heap {
	uint32_t magic;
	uint32_t size;             /* bytes in the data region */
	uint32_t bump;             /* first offset never handed out */
	uint32_t live;             /* blocks currently allocated */
	uint32_t entries;          /* table entries in use */
	uint32_t refused;          /* frees that named something this heap never gave out */
	struct cup_heap_block blocks[CUP_HEAP_MAX_BLOCKS];
};

struct cup_range {
	uint64_t start, end;      /* user virtual range, end exclusive */
	uint64_t flags;           /* the page flags it was mapped with */
};

/*
 * True when every page of [ptr, ptr+len) is covered by a range that allows the access. The check
 * is per page, not by the start address: a write that begins in .data and runs into .text must be
 * refused at the boundary rather than granted because it began somewhere writable.
 */
#define CUP_RANGE_PAGE 4096ULL
static inline bool cup_range_allows(const struct cup_range *r, unsigned n,
				    uint64_t ptr, uint64_t len, bool write)
{
	if (len == 0)
		return true;                       /* an empty buffer: nothing to copy */
	if (ptr + len < ptr)
		return false;                      /* the range wraps the address space */
	uint64_t first = ptr & ~(CUP_RANGE_PAGE - 1);
	uint64_t last = (ptr + len - 1) & ~(CUP_RANGE_PAGE - 1);
	for (uint64_t page = first;; page += CUP_RANGE_PAGE) {
		bool allowed = false;
		for (unsigned i = 0; i < n; i++) {
			if (page < r[i].start || page >= r[i].end)
				continue;
			if (write && !(r[i].flags & VM_W))
				continue;          /* read-only range: not this access */
			allowed = true;
			break;
		}
		if (!allowed)
			return false;
		if (page >= last)
			break;                     /* the last page, and no overflow past it */
	}
	return true;
}

#endif
