/* SPDX-License-Identifier: Apache-2.0
 *
 * A Win32 program that calls a DLL whose exports are written in Cinder (luamath.dll):
 *   Add(40, 2)          -> 42
 *   Mul(6, 7)           -> 42
 *   Shout("hey", buf, 64) -> writes "hey!" into buf, returns 4
 *   Boom(1)             -> the module divides by zero; the call fails and returns 0
 * then ExitProcess(Add + Mul*1000 + len*100000 + Boom) = 442042.
 * Imports: luamath.dll Add/Mul/Shout/Boom (first table), kernel32 ExitProcess (second table).
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 192
	.section .iat2, "aw", @progbits
	.globl iat2
iat2:	.space 192
	.section .iat3, "aw", @progbits
	.globl iat3
iat3:	.space 192

	.text
	.globl _start
_start:
	sub	$0x88, %rsp		/* shadow space, 64 bytes of buffer, keeps RSP aligned */
	lea	0x20(%rsp), %rbx	/* RBX: the buffer */
	xor	%r12d, %r12d		/* R12: the exit code being built */
	mov	$40, %ecx
	mov	$2, %edx
	call	*iat+0(%rip)
	add	%rax, %r12
	mov	$6, %ecx
	mov	$7, %edx
	call	*iat+8(%rip)
	imul	$1000, %rax, %rax
	add	%rax, %r12
	lea	hey(%rip), %rcx
	mov	%rbx, %rdx
	mov	$64, %r8d
	call	*iat+16(%rip)
	imul	$100000, %rax, %rax
	add	%rax, %r12
	mov	$1, %ecx
	call	*iat+24(%rip)
	add	%rax, %r12
	mov	%r12d, %ecx
	call	*iat2+0(%rip)
	ud2
hey:	.asciz "hey"
