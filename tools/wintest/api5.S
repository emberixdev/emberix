/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix API test, fifth program: the entry page cannot be written.
 *
 * The gate's entries are code the kernel wrote, in the program's own address space, read-only and
 * executable. This program reads its own import address out of its IAT - the address of the slot
 * the kernel wrote for it - and writes one byte there. That has to be a page fault: a program that
 * could rewrite its own entry could put any number in it.
 *
 * Exiting at all is the failure: the only correct outcome is a fault, and the boot says so.
 *
 * Imports, in order (all kernel32):
 *   0 GetVersion    1 ExitProcess
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 16

	.text
	.globl _start
_start:
	sub	$0x40, %rsp
	and	$-16, %rsp

	/* the address of this program's own entry, out of its own import table */
	mov	iat+0(%rip), %rax
	movb	$0x90, (%rax)			/* must fault here */

	/* still running means the write landed: say so, and name the check */
	mov	$1, %ecx
	call	*iat+8(%rip)			/* ExitProcess(1) */
