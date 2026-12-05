/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Kernel entry, reached from the UEFI loader or from BIOS stage 2.
 *   %rdi = boot information pointer, %rsi = boot magic.
 * Interrupts are off, we run on firmware-provided paging and GDT, and the
 * stack is whatever the loader left behind: switch to our own immediately.
 */
#include <emberix/layout.h>

	.section .text.boot, "ax"
	.globl _start
_start:
	cli
	cld
	movq %rdi, %r12
	movq %rsi, %r13
	rdtsc
	shlq $32, %rdx
	orq  %rdx, %rax
	movq %rax, %r14

	/* Clear .bss (the BIOS path loads a flat binary without it). */
	leaq __bss_start(%rip), %rdi
	leaq __bss_end(%rip), %rcx
	subq %rdi, %rcx
	xorl %eax, %eax
	rep stosb

	leaq boot_stack(%rip), %rsp
	addq $BOOT_STACK_SIZE, %rsp
	xorl %ebp, %ebp

	movq %r12, %rdi
	movq %r13, %rsi
	movq %r14, %rdx
	call kernel_early
	call kmain
1:	cli
	hlt
	jmp 1b

	.section .note.GNU-stack,"",@progbits
