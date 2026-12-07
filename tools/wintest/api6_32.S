/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix API test, sixth program, 32-bit: the same checks as api6.S, called the way a 32-bit
 * Windows program calls them - cdecl, arguments on the stack, the caller cleaning up - because a
 * calling convention is part of the path and a 64-bit register argument proves nothing about it.
 *
 * Imports, in order (msvcrt table 1 at 0x30A0, kernel32 table 2 at 0x3160):
 *   0 malloc   1 free   2 memcpy   3 memmove   4 memcmp     0 ExitProcess
 *
 * The result is written where the kernel reads it when the program stops: 0x501000 holds the
 * check that failed, 0 means all of them held. Every reference to the import tables is an absolute
 * address, which is why this image is loadable only at the base it was linked for.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 48
	.section .iat2, "aw", @progbits
	.globl iat2
iat2:	.space 8

	.text
	.globl _start
_start:
	/* A page of zeros proves nothing: a program that faults on its first instruction leaves one
	 * too. So the first thing this program does is say it arrived, and the last thing it does is
	 * say the checks held. The kernel reads both. */
	movl	$0x600D, 0x501008
	pushl	$0x40
	call	*iat+0				/* malloc(0x40) */
	addl	$4, %esp
	movl	%eax, 0x50100C			/* what the allocator answered */
	testl	%eax, %eax
	jz	bad1
	movl	%eax, %ebx			/* p1 */
	movb	$0x5A, (%ebx)			/* the first byte */
	movb	$0xA5, 0x3f(%ebx)		/* and the last */

	pushl	%ebx
	call	*iat+4				/* free(p1) */
	addl	$4, %esp

	pushl	$0x40
	call	*iat+0				/* malloc(0x40) again */
	addl	$4, %esp
	cmpl	%ebx, %eax
	jne	bad2				/* the freed block must come back */
	movl	%eax, %esi			/* p2 */

	pushl	$16
	pushl	$src
	pushl	%esi
	call	*iat+8				/* memcpy(p2, src, 16) */
	addl	$12, %esp

	pushl	$16
	pushl	$src
	pushl	%esi
	call	*iat+16				/* memcmp(p2, src, 16): slot 4, not slot 3 */
	addl	$12, %esp
	testl	%eax, %eax
	jnz	bad3

	pushl	$8
	pushl	%esi
	leal	2(%esi), %eax
	pushl	%eax
	call	*iat+12				/* memmove(p2 + 2, p2, 8) */
	addl	$12, %esp

	pushl	%esi
	call	*iat+4				/* free(p2) */
	addl	$4, %esp

	movl	$0, 0x501000
	/* The exit code is 42, not 0, and that is the point: a program that only ever exits 0
	 * cannot tell a kernel that carries its code through from one that answers with a zero it
	 * made up. The kernel reads both the mark page and this number. */
	pushl	$42
	call	*iat2+0				/* ExitProcess(42) */

bad1:	movl	$1, 0x501000
	pushl	$1
	call	*iat2+0
bad2:	movl	$2, 0x501000
	pushl	$2
	call	*iat2+0
/* memcmp disagreed: keep what it said, so the line the kernel prints names the check and the
 * answer instead of leaving the reader to guess which call went wrong. */
bad3:	movl	$3, 0x501000
	movl	%eax, 0x501004
	pushl	$3
	call	*iat2+0

src:	.ascii "0123456789abcdef"
