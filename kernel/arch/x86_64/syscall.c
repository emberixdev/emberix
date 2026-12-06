/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SYSCALL/SYSRET setup (Milestone 4).
 *
 * STAR is arranged so the CPU picks the right selectors on both instructions:
 *   SYSCALL: CS = 0x08 (kernel code), SS = 0x10 (kernel data)
 *   SYSRET : CS = STAR[63:48] + 16 = 0x28 (user code), SS = STAR[63:48] + 8 = 0x20 (user data)
 * which is why the GDT was laid out that way in Milestone 1 and why this file does not
 * touch the GDT at all.
 *
 * FMASK clears IF, TF, DF and AC on entry: a system call starts with interrupts off and a
 * clean direction flag, so the kernel side is atomic with respect to the timer.
 */
#include <kernel.h>
#include <emberix/layout.h>
#include "cpu.h"

#define MSR_STAR   0xC0000081u
#define MSR_LSTAR  0xC0000082u
#define MSR_FMASK  0xC0000084u
#define EFER_SCE   (1ULL << 0)

#define USER_CS_BASE 0x18ULL               /* +8 = 0x20 user data, +16 = 0x28 user code */
#define FMASK_BITS   (0x200ULL | 0x100ULL | 0x400ULL | 0x40000ULL)

/* The syscall entry stub reads these; they are per-CPU in spirit and one CPU today. */
uint64_t g_kernel_rsp;
uint64_t g_user_rsp;

void syscall_entry(void);

void syscall_set_kernel_stack(uint64_t top) { g_kernel_rsp = top; }
uint64_t syscall_get_kernel_stack(void) { return g_kernel_rsp; }

void syscall_init(void)
{
	wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_SCE);
	wrmsr(MSR_STAR, (USER_CS_BASE << 48) | ((uint64_t)SEL_KERNEL_CS << 32));
	wrmsr(MSR_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
	wrmsr(MSR_FMASK, FMASK_BITS);
}
