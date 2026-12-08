/* SPDX-License-Identifier: Apache-2.0
 *
 * The pointer rule for a Cup's Spark calls: inside a mapped range, never past it, no
 * wrapping, a write only into a writable range, and a zero-length buffer allowed.
 */
#include <stdint.h>
#include "harness.h"
#include "../kernel/core/cup_mem.h"

int main(void)
{
	/* text (read+execute), data (read+write), stack (read+write) */
	struct cup_range r[3] = {
		{ 0x8000000000ULL, 0x8000001000ULL, VM_P | VM_U },
		{ 0x8000001000ULL, 0x8000002000ULL, VM_P | VM_U | VM_W | VM_NX },
		{ 0x80000FF000ULL, 0x8000100000ULL, VM_P | VM_U | VM_W | VM_NX },
	};

	CHECK(cup_range_allows(r, 3, 0x8000000000ULL, 16, false));
	CHECK(cup_range_allows(r, 3, 0x8000000FF0ULL, 16, false));    /* ends at the edge */
	CHECK(cup_range_allows(r, 3, 0x80000FFFF0ULL, 16, false));    /* top of the stack */
	CHECK(cup_range_allows(r, 3, 0x8000001000ULL, 16, true));
	CHECK(cup_range_allows(r, 3, 0x80000FF000ULL, 4096, true));
	CHECK(!cup_range_allows(r, 3, 0x8000000000ULL, 16, true));    /* write into text */
	CHECK(!cup_range_allows(r, 3, 0x8000000FF0ULL, 17, false));   /* past the end */
	/* a buffer that straddles .data and .text is refused, as a write and as a read: the whole
	 * buffer must sit inside one range, which is stricter than checking each page */
	CHECK(!cup_range_allows(r, 3, 0x8000001FF8ULL, 16, true));
	CHECK(!cup_range_allows(r, 3, 0x8000001FF8ULL, 16, false));
	CHECK(!cup_range_allows(r, 3, 0x8000002000ULL, 1, false));    /* just past */
	CHECK(!cup_range_allows(r, 3, 0x0ULL, 1, false));
	CHECK(!cup_range_allows(r, 3, 0xFFFFFFFFFFFFF000ULL, 1, false));
	CHECK(!cup_range_allows(r, 3, 0xFFFFFFFFFFFFFFF8ULL, 16, false));  /* wraps */
	CHECK(!cup_range_allows(r, 3, 0x80000FFFF8ULL, 16, false));   /* runs off the stack */
	CHECK(cup_range_allows(r, 3, 0x8000001000ULL, 0, true));      /* empty is a no-op */
	CHECK(cup_range_allows(r, 3, 0x0ULL, 0, false));
	CHECK(!cup_range_allows(r, 0, 0x8000001000ULL, 1, false));    /* no ranges */
	CHECK(cup_range_allows(r, 1, 0x8000000000ULL, 1, false));
	CHECK(!cup_range_allows(r, 1, 0x8000001000ULL, 1, false));
	TEST_DONE();
}
