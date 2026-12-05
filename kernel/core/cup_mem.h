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

struct cup_range {
	uint64_t start, end;      /* user virtual range, end exclusive */
	uint64_t flags;           /* the page flags it was mapped with */
};

/* True when [ptr, ptr+len) sits inside one of the ranges, and writable if a write is asked for. */
static inline bool cup_range_allows(const struct cup_range *r, unsigned n,
				    uint64_t ptr, uint64_t len, bool write)
{
	if (len == 0)
		return true;                       /* an empty buffer: nothing to copy */
	if (ptr + len < ptr)
		return false;                      /* the range wraps the address space */
	for (unsigned i = 0; i < n; i++) {
		if (ptr < r[i].start || ptr + len > r[i].end)
			continue;
		if (write && !(r[i].flags & VM_W))
			return false;              /* read-only range: no copy-out into it */
		return true;
	}
	return false;
}

#endif
