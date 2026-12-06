/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix API test, second program: the sync and identity imports, called and checked the same
 * way the first program checks memory and files. It is a separate program because the PE writer
 * gives one import section per DLL and a program that wants more than 23 kernel32 imports needs a
 * second section; splitting the tests keeps each program inside that limit instead of bending it.
 *
 * Imports, in order (all kernel32):
 *   0 InitializeCriticalSection   1 DeleteCriticalSection
 *   2 EnterCriticalSection        3 LeaveCriticalSection
 *   4 InterlockedIncrement        5 InterlockedDecrement
 *   6 TlsAlloc                    7 TlsSetValue           8 TlsGetValue
 *   9 WaitForSingleObject         10 GetLastError         11 ExitProcess
 *
 * Exit code 0 means every check passed; 1 means one failed.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 192

	.text
	.globl _start
_start:
	sub	$0x88, %rsp		/* 0x20 shadow, then locals */

	/* a critical section the program owns: initialize, enter, leave, delete */
	lea	0x40(%rsp), %rcx
	call	*iat+0(%rip)
	movl	$0, 0x40(%rsp)		/* it must be cleared by Initialize */
	lea	0x40(%rsp), %rcx
	call	*iat+0(%rip)
	lea	0x40(%rsp), %rcx
	call	*iat+16(%rip)		/* Enter */
	cmpl	$1, 0x40(%rsp)		/* the count is visible, and it is one */
	mov	$1, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+16(%rip)		/* Enter twice: two */
	cmpl	$2, 0x40(%rsp)
	mov	$2, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+24(%rip)		/* Leave */
	cmpl	$1, 0x40(%rsp)
	mov	$3, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+24(%rip)
	cmpl	$0, 0x40(%rsp)
	mov	$4, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+8(%rip)		/* Delete */

	/* the interlocked pair are real atomics on the program's own memory */
	movl	$7, 0x44(%rsp)
	lea	0x44(%rsp), %rcx
	call	*iat+32(%rip)
	cmp	$8, %rax
	mov	$5, %ecx
	jne	fail
	cmpl	$8, 0x44(%rsp)		/* and the memory really changed */
	mov	$6, %ecx
	jne	fail
	lea	0x44(%rsp), %rcx
	call	*iat+40(%rip)
	cmp	$7, %rax
	mov	$7, %ecx
	jne	fail

	/* TLS: allocate a slot, put a word in it, read it back */
	call	*iat+48(%rip)
	cmp	$-1, %eax
	mov	$8, %ecx
	je	fail
	mov	%eax, 0x48(%rsp)
	mov	%rax, %rcx
	mov	$1234, %rdx
	call	*iat+56(%rip)
	cmp	$1, %rax
	mov	$9, %ecx
	jne	fail
	mov	0x48(%rsp), %ecx	/* the index is 32 bits: read it as 32 bits, or the
					 * upper half of the qword is whatever was on the stack */
	call	*iat+64(%rip)
	cmp	$1234, %rax
	mov	$10, %ecx
	jne	fail

	/* WaitForSingleObject must refuse and say why, not pretend the wait happened */
	xor	%ecx, %ecx
	xor	%edx, %edx
	call	*iat+72(%rip)
	cmp	$0xFFFFFFFF, %eax	/* WAIT_FAILED */
	mov	$11, %ecx
	jne	fail
	call	*iat+80(%rip)		/* GetLastError */
	cmp	$50, %rax		/* ERROR_NOT_SUPPORTED */
	mov	$12, %ecx
	jne	fail

	xor	%ecx, %ecx
	call	*iat+88(%rip)		/* ExitProcess(0) */
fail:
	/* the exit code is the number of the check that failed, so the test can say which */
	call	*iat+88(%rip)		/* ExitProcess(stage) */
