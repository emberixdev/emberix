/* SPDX-License-Identifier: Apache-2.0 */
#ifndef ARCH_TRAP_H
#define ARCH_TRAP_H
#include <emberix/types.h>

/* Layout must match isr_common in isr.S (lowest address first). */
struct trapframe {
	uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
	uint64_t rdi, rsi, rbp, rbx, rdx, rcx, rax;
	uint64_t vector, error;
	uint64_t rip, cs, rflags, rsp, ss;
};

void interrupt_dispatch(struct trapframe *tf);

/* A fault taken with CPL 3 is the program's fault, not the kernel's: the Cup is killed, the
 * kernel carries on. Anything else is a kernel bug and panics. */
enum trap_action { TRAP_PANIC = 0, TRAP_KILL_CUP = 1 };

static inline enum trap_action trap_classify(uint64_t cs)
{
	return (cs & 3) == 3 ? TRAP_KILL_CUP : TRAP_PANIC;
}

static inline const char *exception_name(unsigned v)
{
	static const char *const names[32] = {
		"divide error", "debug", "non-maskable interrupt", "breakpoint",
		"overflow", "bound range exceeded", "invalid opcode", "device not available",
		"double fault", "coprocessor segment overrun", "invalid TSS", "segment not present",
		"stack-segment fault", "general protection fault", "page fault", "reserved (15)",
		"x87 floating-point exception", "alignment check", "machine check",
		"SIMD floating-point exception", "virtualization exception",
		"control protection exception", "reserved (22)", "reserved (23)",
		"reserved (24)", "reserved (25)", "reserved (26)", "reserved (27)",
		"hypervisor injection exception", "VMM communication exception",
		"security exception", "reserved (31)",
	};
	return v < 32 ? names[v] : "unknown vector";
}
__attribute__((noreturn)) void exception_panic(const struct trapframe *tf);
#endif
