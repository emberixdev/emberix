/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix API test, fourth program: the gate's own entry page.
 *
 * The point of the page is that the number a gate call acts on comes from the code the syscall
 * was made at, not from a register the program owns. So this program does both: it calls its own
 * import the way a program is supposed to, through the address in its import table, and then it
 * makes the same call by hand - selector in %eax, syscall - which must come back refused.
 *
 * Imports, in order (all kernel32):
 *   0 GetVersion    1 ExitProcess
 *
 * Exit code 0 means every check passed; anything else is the number of the check that failed, so
 * a red run names itself.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 16

	.text
	.globl _start
_start:
	sub	$0x40, %rsp
	and	$-16, %rsp

	/* check 1: its own import works, through the entry the kernel wrote for it */
	call	*iat+0(%rip)			/* GetVersion() */
	test	%rax, %rax
	mov	$1, %ecx
	je	fail

	/* check 2: the same selector, made by hand: the RIP is not in the entry page, so the gate
	 * must refuse it rather than serve it out of %rax */
	xor	%edi, %edi
	xor	%esi, %esi
	xor	%edx, %edx
	xor	%r10d, %r10d
	xor	%r8d, %r8d
	mov	$0x10000, %eax
	syscall
	cmp	$2, %rax			/* SPARK_E_PROHIBITED */
	mov	$2, %ecx
	jne	fail

	/* check 3: a selector this program never imported, made by hand, refused the same way */
	mov	$0x10001, %eax
	syscall
	cmp	$2, %rax
	mov	$3, %ecx
	jne	fail

	/* check 4: and a refusal did not break the program: its own entry still works */
	call	*iat+0(%rip)
	test	%rax, %rax
	mov	$4, %ecx
	je	fail

	xor	%ecx, %ecx
	call	*iat+8(%rip)			/* ExitProcess(0) */
fail:
	call	*iat+8(%rip)			/* ExitProcess(the number of the check) */
