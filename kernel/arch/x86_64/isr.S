/* SPDX-License-Identifier: Apache-2.0 */
/*
 * 256 interrupt stubs, 32 bytes each, contiguous, so the IDT setup can compute
 * each address as isr_stubs + 16 * vector. Vectors with a CPU-pushed error code
 * skip the dummy push so the trapframe always has the same shape.
 */
	.altmacro
	.macro ISR_STUB vec
	.balign 32
	/* Before anything else, and before any lock or formatting: raw bytes to COM1 saying which
	 * vector the CPU actually took. If a frame cannot be built or a handler hangs, this is the
	 * only witness left. rax and rdx are saved on the stack the CPU just used.
	 *
	 * The port goes in dx, not as an immediate: `outb %al, $0x3f8` truncates to 8 bits and
	 * writes to port 0xF8 instead, and the run then shows no markers at all - which is
	 * indistinguishable from "the CPU never got here". A marker test that reports nothing
	 * gets disassembled before it is believed. The NUL before the letter is there because a
	 * NUL cannot occur in the text log, so the marker can be found and decoded. */
	pushq %rax
	pushq %rdx
	movw $0x3f8, %dx
	xorl %eax, %eax            /* a NUL first: it cannot appear in the text log */
	outb %al, %dx
	movb $0x56, %al            /* 'V' */
	outb %al, %dx
	xorl %eax, %eax
	movb $\vec, %al
	outb %al, %dx
	popq %rdx
	popq %rax
	.if (\vec == 8) || ((\vec >= 10) && (\vec <= 14)) || (\vec == 17) || (\vec == 21) || (\vec == 29) || (\vec == 30)
	.else
	pushq $0
	.endif
	pushq $\vec
	jmp isr_common
	.endm

	.text
	.balign 32
	.globl isr_stubs
isr_stubs:
	.set vec, 0
	.rept 256
	ISR_STUB %vec
	.set vec, vec + 1
	.endr
	.balign 32
	.globl isr_stubs_end
isr_stubs_end:

/*
 * The 32-bit gate's entry. A compat-mode interrupt arrives on a 64-bit interrupt gate, so the
 * CPU pushes the long-mode frame whatever mode the program was in: RIP, CS, RFLAGS, RSP, SS, each
 * eight bytes, with the program's EIP and ESP zero-extended into the first and fourth. That is
 * what the handler reads and what the fault path already proves on this machine. The callee-saved
 * registers are kept because a 32-bit program expects them back; RAX is left holding the
 * handler's answer, which is the only way to return a value to a program whose EAX the CPU did
 * not save.
 */
	.balign 16
	.globl isr_compat80
isr_compat80:
	pushq %rbx
	pushq %rbp
	pushq %rsi
	pushq %rdi
	pushq %r12
	pushq %r13
	pushq %r14
	pushq %r15
	movq %rax, w32_compat_rax(%rip)  /* what the program left in eax: the CPU does not save it */
	/* leaq, not movq: the frame is at rsp+64, and what the handler needs is its address.
	 * movq loaded the first field of the frame - the return RIP - and passed that as a pointer,
	 * so every check read the gate page's own bytes instead of a frame and refused with "not a
	 * 32-bit frame" whatever the caller did. */
	leaq 64(%rsp), %rdi          /* the compat frame, above the eight saved registers */
	cld
	call w32_gate_compat
	popq %r15
	popq %r14
	popq %r13
	popq %r12
	popq %rdi
	popq %rsi
	popq %rbp
	popq %rbx
	iretq

/*
 * The callback: the gate in the other direction. The kernel calls a program's own function - the
 * CRT's initialisers, an atexit handler - and the program's `ret` comes back through a slot the
 * kernel wrote, so the return is a gate entry like any other and not a promise the kernel waits on.
 *
 * The callback runs on a stack of the kernel's own, not on the thread's kernel stack: an interrupt
 * taken while the callback runs would otherwise push over the frames of the interrupt that called
 * it, and the kernel would come back to somebody else's frame.
 */
	.balign 16
	.globl w32_cb_enter
/* rdi = the callback's address, rsi = the program's stack pointer for it (below the return address
 * the caller pushed), rdx = the flags to give it. Returns the callback's eax. */
w32_cb_enter:
	pushq %rbx
	pushq %rbp
	pushq %r12
	pushq %r13
	pushq %r14
	pushq %r15
	movq %rsp, w32_cb_saved_rsp(%rip)
	movq w32_cb_stack_top(%rip), %rsp
	pushq $0x23                /* ss: the 32-bit user data segment */
	pushq %rsi                 /* esp */
	pushq %rdx                 /* eflags */
	pushq $0x1b                /* cs: 32-bit user code, so the CPU enters compatibility mode */
	pushq %rdi                 /* eip: the callback */
	iretq

	.balign 16
	.globl w32_cb_return
/* Back from a callback: rax holds what it left behind, and the kernel carries on where it stopped.
 * This does not return to its caller - it returns to the kernel code that entered the callback. */
w32_cb_return:
	movq w32_cb_saved_rsp(%rip), %rsp
	popq %r15
	popq %r14
	popq %r13
	popq %r12
	popq %rbp
	popq %rbx
	ret

isr_common:
	pushq %rax
	pushq %rcx
	pushq %rdx
	pushq %rbx
	pushq %rbp
	pushq %rsi
	pushq %rdi
	pushq %r8
	pushq %r9
	pushq %r10
	pushq %r11
	pushq %r12
	pushq %r13
	pushq %r14
	pushq %r15
	cld
	movq %rsp, %rdi
	call interrupt_dispatch
	popq %r15
	popq %r14
	popq %r13
	popq %r12
	popq %r11
	popq %r10
	popq %r9
	popq %r8
	popq %rdi
	popq %rsi
	popq %rbp
	popq %rbx
	popq %rdx
	popq %rcx
	popq %rax
	addq $16, %rsp
	iretq

	.section .note.GNU-stack,"",@progbits
