/* SPDX-License-Identifier: Apache-2.0 */
/*
 * void switch_context(uint64_t *save_rsp, uint64_t new_rsp)
 *
 * Saves the callee-saved registers of the outgoing thread on its own kernel stack, stores
 * that stack pointer through save_rsp, then loads the incoming thread's stack pointer and
 * returns into whatever it was doing. Nothing else is touched: every other register the
 * thread cares about is already saved on its stack, either by the compiler (across this
 * call) or by the interrupt/syscall entry frame.
 */
	.text
	.globl switch_context
	.type switch_context, @function
switch_context:
	pushq %rbp
	pushq %rbx
	pushq %r12
	pushq %r13
	pushq %r14
	pushq %r15
	movq %rsp, (%rdi)          /* prev->rsp = rsp */
	movq %rsi, %rsp            /* rsp = next->rsp */
	popq %r15
	popq %r14
	popq %r13
	popq %r12
	popq %rbx
	popq %rbp
	ret
	.size switch_context, . - switch_context
