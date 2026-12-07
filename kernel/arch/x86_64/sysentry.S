/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The SYSCALL entry path (Milestone 4).
 *
 * A Cup enters the kernel with `syscall`: rax = call selector, rdi/rsi/rdx/r10/r8 = up to
 * five arguments. The CPU switches to the kernel stack from TSS rsp0 on interrupts, but
 * SYSCALL does not: it keeps the user stack pointer, so the first thing here is to move to
 * this thread's kernel stack (g_kernel_rsp, updated on every thread switch).
 *
 *   rax  selector: a Spark call number, or bit 63 set + a pointer to a foreign call name
 *   rdi  a0    rsi  a1    rdx  a2    r10  a3    r8  a4
 *
 * Results come back in rax and rdx (a two-word struct, the SysV rule for a small struct), and
 * EVERY other register is preserved across the call.
 *
 * That last part is not decoration. 0.4.4-m4 kept only the callee-saved set, so a program that
 * made a call with a live pointer in rdi, rsi, r8, r9 or r10 found a kernel value there
 * afterwards: the demo printed its first line, then called put() with a pointer into kernel
 * rodata and took a #PF. A syscall is entered from an inline asm block in a normal C
 * function, so from the program's side it must behave like a call that keeps every register
 * but the two result words.
 * Interrupts stay off for the duration (MSR_SFMASK clears IF), so the whole call is atomic
 * with respect to the timer. That is the conservative choice for the first release; a long
 * call that wants to be preemptible will say so and re-enable IF itself.
 */
	.text
	.globl syscall_entry
	.globl g_syscall_rip
	.type syscall_entry, @function
syscall_entry:
	/* The first thing, before any state: one raw byte to COM1 ('G' = gate reached) and the
	 * low byte of the selector. If a syscall never gets here, no amount of C-level logging
	 * inside the handler can say so. rax is put back exactly as it was. */
	pushq %rax
	pushq %rdx
	movw $0x3f8, %dx
	xorl %eax, %eax
	outb %al, %dx
	movb $0x47, %al
	outb %al, %dx
	popq %rdx
	popq %rax
	pushq %rax
	pushq %rdx
	movw $0x3f8, %dx
	outb %al, %dx
	popq %rdx
	popq %rax
	/* Where the syscall came from: the CPU puts the return address in rcx, and the Win32
	 * gate takes the call number from that RIP rather than from a register the program
	 * owns. Saved before the stack switch, because the C side runs with rcx reused. */
	movq %rcx, g_syscall_rip(%rip)
	movq %rsp, g_user_rsp(%rip)
	movq g_kernel_rsp(%rip), %rsp
	pushq g_user_rsp(%rip)     /* the user stack pointer comes back at the end */
	pushq %rcx                 /* return address (SYSCALL put it here) */
	pushq %r11                 /* user rflags (SYSCALL put it here) */
	pushq %rbx
	pushq %rbp
	pushq %r12
	pushq %r13
	pushq %r14
	pushq %r15
	pushq %rdi                 /* the argument registers are ours to clobber, not the */
	pushq %rsi                 /* program's: it may hold a live pointer in any of them */
	pushq %r8
	pushq %r9
	pushq %r10

	/* 14 pushes: rsp is 16-byte aligned at the call, so the callee sees the ABI's 8. */

	/* C arguments: (id, a0, a1, a2, a3, a4) -> rdi, rsi, rdx, rcx, r8, r9 */
	movq %r8, %r9              /* a4 */
	movq %r10, %r8             /* a3 */
	movq %rdx, %rcx            /* a2 */
	movq %rsi, %rdx            /* a1 */
	movq %rdi, %rsi            /* a0 */
	movq %rax, %rdi            /* id */

	call syscall_dispatch

	popq %r10
	popq %r9
	popq %r8
	popq %rsi
	popq %rdi
	popq %r15
	popq %r14
	popq %r13
	popq %r12
	popq %rbp
	popq %rbx
	popq %r11
	popq %rcx
	movq (%rsp), %rsp          /* back to the user stack */
	sysretq
	.size syscall_entry, . - syscall_entry

	.data
	.align 8
g_syscall_rip:	.quad 0
