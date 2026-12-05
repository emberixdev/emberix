/* SPDX-License-Identifier: Apache-2.0
 *
 * Which faults kill a Cup and which panic the kernel. A fault taken with CPL 3 is the
 * program's fault: the Cup goes, the kernel carries on. CPL 0 is a kernel bug and panics.
 * Before 0.4.4 every exception panicked, so one bad pointer in a program took the machine down.
 */
#include <stdint.h>
#include <string.h>
#include "harness.h"
#include "trap.h"

int main(void)
{
	CHECK(trap_classify(0x2B) == TRAP_KILL_CUP);          /* user code, RPL 3 */
	CHECK(trap_classify(0x1B) == TRAP_KILL_CUP);          /* 32-bit user code */
	CHECK(trap_classify(0x23) == TRAP_KILL_CUP);
	CHECK(trap_classify(0x08) == TRAP_PANIC);             /* kernel code */
	CHECK(trap_classify(0x10) == TRAP_PANIC);
	CHECK(trap_classify(0x00) == TRAP_PANIC);

	CHECK_STR(exception_name(0), "divide error");
	CHECK_STR(exception_name(6), "invalid opcode");
	CHECK_STR(exception_name(13), "general protection fault");
	CHECK_STR(exception_name(14), "page fault");
	CHECK_STR(exception_name(8), "double fault");
	CHECK_STR(exception_name(32), "unknown vector");
	CHECK_STR(exception_name(255), "unknown vector");
	for (unsigned v = 0; v < 32; v++)
		CHECK(exception_name(v) != NULL && exception_name(v)[0] != '\0');
	TEST_DONE();
}
