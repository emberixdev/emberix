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
 *
 * The slots are in the order the imports are written below, and the first version of this program
 * called memmove where it meant memcmp: the diagnostic said 0 of 16 bytes differed and the call
 * had returned the destination address, which is memmove's return value and not memcmp's.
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
	call	*iat+32(%rip)			/* memcmp(p2, src, 16): slot 4, not slot 3 */
	test	%eax, %eax
	jnz	bad3

	mov	%r13, %rcx
	add	$2, %rcx			/* dst = p2 + 2, above the source */
	mov	%r13, %rdx
	mov	$8, %r8d
	call	*iat+24(%rip)			/* memmove(p2 + 2, p2, 8): slot 3 */

	mov	%r13, %rcx
	call	*iat+8(%rip)			/* free(p2) */
	xor	%ecx, %ecx
	call	*iat2+0(%rip)			/* ExitProcess(0) */

bad1:	mov	$1, %ecx
	jmp	die
bad2:	mov	$2, %ecx
	jmp	die
/* The copy disagreed. An exit code alone would say "not equal" and leave three causes to guess
 * between: memcpy wrote to the wrong place, memcmp read the wrong place, or one of them walked the
 * wrong length. So the program leaves its evidence in the page the kernel reads when it stops:
 * the check, how many of the 16 bytes differ, the first differing pair packed as
 * (index << 16) | (destination byte << 8) | source byte, and both addresses. */
bad3:
	lea	src(%rip), %r14
	mov	$0x8000002000, %r15
	movq	$3, 0(%r15)			/* which check */
	xor	%ebx, %ebx			/* index */
	xor	%r9d, %r9d			/* bytes that differ */
	movq	$-1, %r10			/* first difference, -1 until there is one */
1:	movzbl	(%r13,%rbx), %eax		/* the destination's byte */
	movzbl	(%r14,%rbx), %edx		/* the source's byte */
	cmp	%edx, %eax
	je	2f
	inc	%r9d
	cmpq	$-1, %r10
	jne	2f
	mov	%ebx, %r10d
	shl	$16, %r10
	mov	%eax, %ecx
	shl	$8, %ecx
	or	%rcx, %r10
	or	%rdx, %r10
2:	inc	%rbx
	cmp	$16, %rbx
	jb	1b
	movq	%r9, 8(%r15)
	movq	%r10, 16(%r15)
	movq	%r13, 24(%r15)			/* destination */
	movq	%r14, 32(%r15)			/* source */
	movq	$0x52454344, 56(%r15)			/* the record's magic word */
	mov	$3, %ecx
die:	call	*iat2+0(%rip)			/* ExitProcess(check) */

	/* The bytes to copy. In .text, because only .text goes into the image: the .iat section is a
	 * link-time address for `call *iat+8(%rip)` and the PE writer fills the table itself. */
src:	.ascii "0123456789abcdef"
