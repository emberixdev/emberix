/* SPDX-License-Identifier: Apache-2.0
 *
 * The smallest program that can answer a question: does a Spark call from a ring 3 program reach
 * the kernel at all once the desktop is running? It asks for the console with no description and
 * nothing else - no strings, no prologue beyond the stack, no band. If this arrives and the shell
 * does not, the shell's own code is the difference; if this does not arrive either, the path is.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 16

	.text
	.globl _start
_start:
	mov	$57, %eax		/* gui.console(cols 0, rows 0, NULL, 0) */
	xor	%edi, %edi
	xor	%esi, %esi
	xor	%edx, %edx
	xor	%r10d, %r10d
	syscall
	test	%rax, %rax		/* 1: the console is ours. Anything else: it is not. */
	jle	fail
	xor	%ecx, %ecx
	call	*iat(%rip)		/* ExitProcess(0) */
fail:
	mov	$1, %ecx
	call	*iat(%rip)		/* ExitProcess(1) */
