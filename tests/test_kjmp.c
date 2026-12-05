/* SPDX-License-Identifier: Apache-2.0 */
#include <stdio.h>
#include <stdint.h>
#include "harness.h"
#include "../kernel/core/kjmp.h"

static kjmp_buf jb;
/* through a pointer so the sanitizer does not see a noreturn call on a stack it did not make */
static void (*volatile lj)(kjmp_buf, int) = klongjmp;
static uint64_t seen_arg, seen_rsp;
static uint8_t stk[16384] __attribute__((aligned(16)));

static uint64_t __attribute__((ms_abi, noinline, no_sanitize("address"))) callee(uint64_t a)
{
	seen_arg = a;
	volatile uint64_t here;
	seen_rsp = (uint64_t)(uintptr_t)&here;
	return 0;
}
static uint64_t __attribute__((ms_abi, noinline, no_sanitize("address"))) leaver(uint64_t a)
{
	seen_arg = a;
	lj(jb, 7);
	return 0;
}
static uint64_t __attribute__((ms_abi, noinline, no_sanitize("address"))) nester(uint64_t a)
{
	/* a deep-ish call chain that then leaves, like ExitProcess from a window procedure */
	volatile char pad[512];
	static int depth;
	pad[0] = (char)a;
	if (depth++ < 8)
		return nester(a) + pad[0];
	depth = 0;
	lj(jb, 9);
	return 0;
}

__attribute__((no_sanitize("address"))) int main(void)
{
	
	int r = ksetjmp(jb);
	if (r == 0)
		lj(jb, 5);
	CHECK(r == 5);
	r = ksetjmp(jb);
	if (r == 0)
		lj(jb, 0);
	CHECK(r == 1);                                  /* 0 becomes 1, as setjmp does */

	kenter((uint64_t)(uintptr_t)callee, stk + sizeof stk);
	CHECK(seen_rsp >= (uint64_t)(uintptr_t)stk && seen_rsp < (uint64_t)(uintptr_t)(stk + sizeof stk));
	r = ksetjmp(jb);
	if (r == 0)
		kenter((uint64_t)(uintptr_t)leaver, stk + sizeof stk);
	CHECK(r == 7);
	r = ksetjmp(jb);
	if (r == 0)
		kenter((uint64_t)(uintptr_t)nester, stk + sizeof stk);
	CHECK(r == 9);
	/* the caller's stack and callee-saved registers survive the round trip */
	volatile uint64_t guard = 0x1234abcd;
	for (volatile int i = 0; i < 100; i++) {
		r = ksetjmp(jb);
		if (r == 0)
			kenter((uint64_t)(uintptr_t)leaver, stk + sizeof stk);
	}
	CHECK(guard == 0x1234abcd);
	TEST_DONE();
}
