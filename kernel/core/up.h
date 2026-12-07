/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A program's pointer, as a type that cannot be dereferenced.
 *
 * The kernel runs a Spark call on its own address space, so a program's virtual address is not
 * an address the kernel can follow: it is a number that has to be translated through that Cup's
 * own tables. Saying so in the type system is the point of this header. A parameter declared
 * `struct up` cannot be cast to a pointer without `up_make`, which appears once per boundary,
 * and after that the only way to reach the bytes is the two helpers below - so a call site that
 * tries to follow a program's address is a build error rather than a fault that appears only
 * when a Cup's tables differ from the kernel's.
 *
 * Both helpers validate the whole range before touching any of it: a copy is never half done
 * because the second page was bad. Both take the length, so a program cannot ask for a
 * translation that runs off the end of its own space.
 */
#ifndef CORE_UP_H
#define CORE_UP_H
#include <emberix/types.h>

struct cup;

struct up {
	uint64_t va;
};

static inline struct up up_make(uint64_t va) { return (struct up){ va }; }
static inline struct up up_add(struct up p, size_t n) { return (struct up){ p.va + n }; }

/* True when [p, p+len) lies inside a range this Cup owns (and is writable, if a write is asked). */
bool up_range_ok(const struct cup *c, struct up p, size_t len, bool write);

/* Copy len bytes from the program into kernel memory, or from kernel memory into the program.
 * False when any part of the range is not the program's: nothing is copied in that case. */
bool up_copy_in(const struct cup *c, void *dst, struct up src, size_t len);
bool up_copy_out(const struct cup *c, struct up dst, const void *src, size_t len);

#endif
