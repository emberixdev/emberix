/* SPDX-License-Identifier: Apache-2.0
 *
 * A program that misbehaves on purpose: it writes to TARGET, an address that is not its own
 * (0x1000: unmapped, or 0x200000: the kernel's text, mapped supervisor-only), then would call
 * ExitProcess(99). In ring 3 the write is a page fault, the kernel kills this program and says
 * so in the log, and the desktop keeps running. In ring 0 it would not be contained, which is why
 * `exe3` exists. Used by `exe3 /Apps/fault-low.exe` and `exe3 /Apps/fault-kernel.exe`.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 192
	.text
	.globl _start
_start:
	sub	$0x28, %rsp
	/* Take the screen first, then fault: the screen is the one thing a dead program must
	 * never keep, and a teardown that stopped giving it back has to fail a check. */
	mov	$57, %eax		/* gui.console(0, 0, NULL, 0) */
	xor	%edi, %edi
	xor	%esi, %esi
	xor	%edx, %edx
	xor	%r10d, %r10d
	syscall
	mov	$TARGET, %eax
	movq	$0x41, (%rax)
	mov	$99, %ecx
	call	*iat+0(%rip)
	add	$0x28, %rsp
	ret
