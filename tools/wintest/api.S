/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix API test: a Win32 program that calls the personality's memory, string and identity
 * imports in order and checks every answer. It exists so that no Win32 handler is "done" because
 * it compiled: if a name is bound but never reached, this program's log line is missing, and
 * tests/test_exe.c fails on the missing line.
 *
 * Imports, in the order tools/mkpexe2.py is given them (all kernel32):
 *   0 GetProcessHeap   1 HeapAlloc   2 HeapSize      3 HeapFree
 *   4 GlobalAlloc      5 GlobalLock  6 GlobalSize    7 GlobalUnlock
 *   8 GlobalFree       9 lstrlenW    10 GetACP       11 SetLastError
 *   12 GetLastError    13 GetCurrentProcessId        14 GetCurrentThreadId
 *   15 ExitProcess
 *
 * Exit code 0 means every check passed; 1 means one failed and the log says which.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 192

	.text
	.globl _start
_start:
	sub	$0xC8, %rsp		/* 0x20 shadow, 0x20-0x58 outgoing arguments, locals above */

	/* GetProcessHeap: a handle that is not zero */
	call	*iat+0(%rip)
	mov	%rax, 0x20(%rsp)
	test	%rax, %rax
	jz	fail

	/* HeapAlloc(heap, HEAP_ZERO_MEMORY, 64): a block, and every byte of it zero */
	mov	0x20(%rsp), %rcx
	mov	$8, %rdx
	mov	$64, %r8
	call	*iat+8(%rip)
	test	%rax, %rax
	jz	fail
	mov	%rax, 0x28(%rsp)
	cmpb	$0, (%rax)
	jne	fail
	cmpb	$0, 63(%rax)
	jne	fail

	/* HeapSize(heap, 0, block): at least what was asked for */
	mov	0x20(%rsp), %rcx
	xor	%edx, %edx
	mov	0x28(%rsp), %r8
	call	*iat+16(%rip)
	cmp	$64, %rax
	jb	fail

	/* HeapFree(heap, 0, block): true */
	mov	0x20(%rsp), %rcx
	xor	%edx, %edx
	mov	0x28(%rsp), %r8
	call	*iat+24(%rip)
	cmp	$1, %rax
	jne	fail

	/* GlobalAlloc(GMEM_ZEROINIT, 32), then the lock, the size, the unlock and the free */
	mov	$2, %rcx		/* GMEM_ZEROINIT */
	mov	$32, %rdx		/* the size, which is the second argument */
	call	*iat+32(%rip)
	test	%rax, %rax
	jz	fail
	mov	%rax, 0x30(%rsp)
	cmpb	$0, 31(%rax)
	jne	fail
	mov	0x30(%rsp), %rcx
	call	*iat+40(%rip)
	cmp	0x30(%rsp), %rax
	jne	fail
	mov	0x30(%rsp), %rcx
	call	*iat+48(%rip)
	cmp	$32, %rax
	jb	fail
	mov	0x30(%rsp), %rcx
	call	*iat+56(%rip)
	cmp	$1, %rax
	jne	fail
	mov	0x30(%rsp), %rcx
	call	*iat+64(%rip)
	test	%rax, %rax
	jnz	fail

	/* lstrlenW("ABC") is three */
	lea	abc(%rip), %rcx
	call	*iat+72(%rip)
	cmp	$3, %rax
	jne	fail

	/* GetACP is 1252 */
	call	*iat+80(%rip)
	cmp	$1252, %rax
	jne	fail

	/* SetLastError(42) then GetLastError is 42 */
	mov	$42, %rcx
	call	*iat+88(%rip)
	call	*iat+96(%rip)
	cmp	$42, %rax
	jne	fail

	/* one process, one thread: both ids are 1 */
	call	*iat+104(%rip)
	cmp	$1, %rax
	jne	fail
	call	*iat+112(%rip)
	cmp	$1, %rax
	jne	fail


	/* a file round trip: create /api.txt, write two bytes, rewind, read them back, close */
	lea	fname(%rip), %rcx
	xor	%edx, %edx
	xor	%r8d, %r8d
	xor	%r9d, %r9d
	movq	$2, 0x20(%rsp)		/* CREATE_ALWAYS */
	movq	$0, 0x28(%rsp)
	movq	$0, 0x30(%rsp)
	call	*iat+128(%rip)
	cmp	$-1, %rax
	je	fail
	mov	%rax, 0x60(%rsp)	/* the handle */

	mov	%rax, %rcx
	lea	hi(%rip), %rdx
	mov	$2, %r8
	lea	0x68(%rsp), %r9		/* bytes written */
	movq	$0, 0x20(%rsp)
	call	*iat+144(%rip)
	test	%rax, %rax
	jz	fail
	cmpl	$2, 0x68(%rsp)
	jne	fail

	mov	0x60(%rsp), %rcx
	xor	%edx, %edx
	xor	%r8d, %r8d
	xor	%r9d, %r9d
	call	*iat+152(%rip)		/* SetFilePointer back to the start */

	mov	0x60(%rsp), %rcx
	lea	0x70(%rsp), %rdx
	mov	$2, %r8
	lea	0x6C(%rsp), %r9		/* bytes read */
	movq	$0, 0x20(%rsp)
	call	*iat+136(%rip)
	test	%rax, %rax
	jz	fail
	cmpl	$2, 0x6C(%rsp)
	jne	fail
	cmpb	$104, 0x70(%rsp)	/* 'h' */
	jne	fail
	cmpb	$105, 0x71(%rsp)	/* 'i' */
	jne	fail

	mov	0x60(%rsp), %rcx
	call	*iat+160(%rip)
	cmp	$1, %rax
	jne	fail


	xor	%ecx, %ecx
	call	*iat+120(%rip)		/* ExitProcess(0) */
fail:
	mov	$1, %ecx
	call	*iat+120(%rip)		/* ExitProcess(1) */

	/* the string lives in .text: only .text is copied into the image */
	.align 2
abc:	.ascii	"A\0B\0C\0\0\0"
	.align 2
fname:	.short	47,97,112,105,46,116,120,116,0	/* "/api.txt" */
hi:	.ascii	"hi"
