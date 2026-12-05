/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SYSCALL/SYSRET entry (Milestone 4).
 *
 * One CPU, so the kernel stack the entry stub loads is a single global that the
 * scheduler updates on every thread switch (sched_on_switch -> syscall_set_kernel_stack).
 * With SMP this becomes a per-CPU value read through GS; the call sites stay the same.
 */
#ifndef EMBERIX_ARCH_X86_64_SYSCALL_H
#define EMBERIX_ARCH_X86_64_SYSCALL_H

#include <kernel.h>

void syscall_init(void);
void syscall_set_kernel_stack(uint64_t top);

extern uint64_t g_kernel_rsp;
extern uint64_t g_user_rsp;

#endif
