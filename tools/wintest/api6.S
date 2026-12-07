/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix API test, sixth program: the C runtime's memory functions, called by a program rather
 * than printed in a table.
 *
 * A served entry that nothing calls is a claim, not a fact: a wrong implementation and a right one
 * look exactly the same in a table. So this program mallocs, writes the first and last byte of the
 * block, frees it, allocates again and checks it got the same address back, then copies through
 * memcpy and memmove and compares with memcmp.
 *
 * The exit code names the check that failed: 1 no block, 2 a different address after the free,
 * 3 the copy did not compare equal. 0 means all of them held.
 *
 * Imports, in order:
 *   0 malloc   1 free   2 memcpy   3 memmove   4 memcmp   (msvcrt, table 1 at 0x30A0)
 *   0 ExitProcess                                          (kernel32, table 2 at 0x3160)
 */
	/* One table per library, at the addresses loop.ld and the PE writer agree on: msvcrt's
	 * five entries at 0x30A0, kernel32's one at 0x3160. The first version of this program called
	 * ExitProcess through slot 5 of the first table, which the loader never writes - the call went
	 * to address zero and the fault said so. Two libraries with different counts is the case that
	 * catches that, which is why it is written this way and not with one library. */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 48
	.section .iat2, "aw", @progbits
	.globl iat2
iat2:	.space 8

	.text
	.globl _start
_start:
	sub	$0x60, %rsp
	and	$-16, %rsp

	mov	$0x40, %ecx
	call	*iat+0(%rip)			/* malloc(0x40) */
	test	%rax, %rax
	jz	bad1
	mov	%rax, %r12			/* p1 */
	movb	$0x5A, (%r12)			/* the first byte of the block */
	movb	$0xA5, 0x3f(%r12)		/* and the last: both ends are really there */

	mov	%r12, %rcx
	call	*iat+8(%rip)			/* free(p1) */

	mov	$0x40, %ecx
	call	*iat+0(%rip)			/* malloc(0x40) again */
	cmp	%r12, %rax
	jne	bad2				/* the freed block must come back */
	mov	%rax, %r13

	lea	src(%rip), %rdx
	mov	%r13, %rcx
	mov	$16, %r8d
	call	*iat+16(%rip)			/* memcpy(p2, src, 16) */

	mov	%r13, %rcx
	lea	src(%rip), %rdx
	mov	$16, %r8d
	call	*iat+24(%rip)			/* memcmp(p2, src, 16) */
	test	%eax, %eax
	jnz	bad3

	mov	%r13, %rcx
	add	$2, %rcx			/* dst = p2 + 2, above the source */
	mov	%r13, %rdx
	mov	$8, %r8d
	call	*iat+32(%rip)			/* memmove(p2 + 2, p2, 8) */

	mov	%r13, %rcx
	call	*iat+8(%rip)			/* free(p2) */
	xor	%ecx, %ecx
	call	*iat2+0(%rip)			/* ExitProcess(0) */

bad1:	mov	$1, %ecx
	jmp	die
bad2:	mov	$2, %ecx
	jmp	die
bad3:	mov	$3, %ecx
die:	call	*iat2+0(%rip)			/* ExitProcess(check) */

	/* The bytes to copy. In .text, because only .text goes into the image: the .iat section is a
	 * link-time address for `call *iat+8(%rip)` and the PE writer fills the table itself. */
src:	.ascii "0123456789abcdef"
