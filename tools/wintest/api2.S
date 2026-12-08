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
 *   12 lstrlenA                   13 MultiByteToWideChar  14 WideCharToMultiByte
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

	/* the program's own store and load, before anything calls the gate: if this fails, the
	 * problem is the program's view of its stack and not the gate at all (check 99) */
	movl	$0x5A5A, 0x40(%rsp)
	movl	0x40(%rsp), %eax
	cmpl	$0x5A5A, %eax
	mov	$99, %ecx
	jne	fail

	/* the stack pointer across a gate call: a call that does not come back to the same rsp
	 * makes every stack read afterwards read the wrong slot (check 98) */
	mov	%rsp, %rbx
	lea	0x40(%rsp), %rcx
	call	*iat+0(%rip)

	/* check 97: the same store and load as 99, but after one gate call has returned. If this
	 * fails and 99 passed, a gate call changes what the program's own stack points at. */
	movl	$0x5A5B, 0x40(%rsp)
	movl	0x40(%rsp), %eax
	cmpl	$0x5A5B, %eax
	mov	$97, %ecx
	jne	fail
	cmp	%rbx, %rsp
	mov	$98, %ecx
	jne	fail

	/* A critical section the program owns, checked against Windows' own field meanings. On x64
	 * the structure is DebugInfo (8 bytes), LockCount (+8), RecursionCount (+12), OwningThread
	 * (+16). LockCount is -1 while free and counts up while held; RecursionCount counts the
	 * owner's entries. An uncontended Enter takes -1 to 0 and 0 to 1 - it is not a counter that
	 * starts at 0, which is what this test used to assert. */
	lea	0x40(%rsp), %rcx
	call	*iat+0(%rip)			/* InitializeCriticalSection */
	cmpl	$-1, 0x48(%rsp)			/* LockCount: -1, free */
	mov	$1, %ecx
	jne	fail
	cmpl	$0, 0x4c(%rsp)			/* RecursionCount: 0, unowned */
	mov	$1, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+16(%rip)			/* Enter, uncontended */
	cmpl	$0, 0x48(%rsp)			/* LockCount -1 -> 0 */
	mov	$2, %ecx
	jne	fail
	cmpl	$1, 0x4c(%rsp)			/* RecursionCount 0 -> 1 */
	mov	$2, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+16(%rip)			/* Enter again: the owner re-enters, so only the
						 * recursion count moves - LockCount counts ownership */
	cmpl	$0, 0x48(%rsp)
	mov	$3, %ecx
	jne	fail
	cmpl	$2, 0x4c(%rsp)
	mov	$3, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+24(%rip)			/* Leave once: still owned */
	cmpl	$1, 0x4c(%rsp)			/* RecursionCount 2 -> 1 */
	mov	$4, %ecx
	jne	fail
	cmpl	$0, 0x48(%rsp)			/* LockCount stays while it is held */
	mov	$4, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+24(%rip)			/* Leave again: released */
	cmpl	$-1, 0x48(%rsp)			/* LockCount back to -1 */
	mov	$41, %ecx
	jne	fail
	cmpl	$0, 0x4c(%rsp)			/* RecursionCount back to 0 */
	mov	$41, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	call	*iat+8(%rip)			/* DeleteCriticalSection */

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

	/* the A/W conversion pair, called the way a CRT calls them: a NUL-terminated string,
	 * the length asked for, then the conversion itself and the way back */
	lea	str_abc(%rip), %rcx
	call	*iat+96(%rip)		/* lstrlenA */
	cmp	$3, %rax
	mov	$13, %ecx
	jne	fail

	xor	%ecx, %ecx		/* CP_ACP */
	xor	%edx, %edx		/* flags */
	lea	str_abc(%rip), %r8
	mov	$-1, %r9		/* srclen: NUL-terminated, and the NUL counts */
	lea	0x50(%rsp), %rax
	mov	%rax, 0x20(%rsp)	/* dst */
	movq	$16, 0x28(%rsp)		/* dstlen, in characters */
	call	*iat+104(%rip)		/* MultiByteToWideChar */
	cmp	$4, %rax		/* three letters and the NUL */
	mov	$14, %ecx
	jne	fail
	cmpw	$0x0061, 0x50(%rsp)	/* 'a' */
	mov	$15, %ecx
	jne	fail
	cmpw	$0x0063, 0x54(%rsp)	/* 'c' */
	mov	$16, %ecx
	jne	fail
	cmpw	$0, 0x56(%rsp)		/* and the NUL was written too */
	mov	$17, %ecx
	jne	fail

	xor	%ecx, %ecx		/* CP_ACP, back the other way */
	xor	%edx, %edx
	lea	0x50(%rsp), %r8		/* the wide string just written */
	mov	$-1, %r9
	lea	0x60(%rsp), %rax
	mov	%rax, 0x20(%rsp)
	movq	$16, 0x28(%rsp)
	movq	$0, 0x30(%rsp)		/* no default character */
	movq	$0, 0x38(%rsp)		/* and no used_default report */
	call	*iat+112(%rip)		/* WideCharToMultiByte */
	cmp	$4, %rax
	mov	$18, %ecx
	jne	fail
	cmpl	$0x00636261, 0x60(%rsp)	/* "abc" and its NUL, back where they started */
	mov	$19, %ecx
	jne	fail

	/* the same pair with UTF-8: one two-byte sequence is one UTF-16 unit, and back again */
	lea	str_utf8(%rip), %rcx
	call	*iat+96(%rip)		/* lstrlenA: two bytes */
	cmp	$2, %rax
	mov	$20, %ecx
	jne	fail

	mov	$65001, %ecx		/* CP_UTF8 */
	xor	%edx, %edx
	lea	str_utf8(%rip), %r8
	mov	$-1, %r9
	lea	0x50(%rsp), %rax
	mov	%rax, 0x20(%rsp)
	movq	$16, 0x28(%rsp)
	call	*iat+104(%rip)		/* MultiByteToWideChar */
	cmp	$2, %rax		/* one character and the NUL */
	mov	$21, %ecx
	jne	fail
	cmpw	$0x00E9, 0x50(%rsp)	/* e-acute */
	mov	$22, %ecx
	jne	fail

	mov	$65001, %ecx		/* and back out to UTF-8 */
	xor	%edx, %edx
	lea	0x50(%rsp), %r8
	mov	$-1, %r9
	lea	0x60(%rsp), %rax
	mov	%rax, 0x20(%rsp)
	movq	$16, 0x28(%rsp)
	movq	$0, 0x30(%rsp)
	movq	$0, 0x38(%rsp)
	call	*iat+112(%rip)		/* WideCharToMultiByte */
	cmp	$3, %rax		/* two bytes and the NUL */
	mov	$23, %ecx
	jne	fail
	cmpb	$0xC3, 0x60(%rsp)	/* the lead byte it came in as */
	mov	$24, %ecx
	jne	fail
	cmpb	$0xA9, 0x61(%rsp)
	mov	$25, %ecx
	jne	fail

	xor	%ecx, %ecx
	call	*iat+88(%rip)		/* ExitProcess(0) */
fail:
	/* Say what failed before exiting. The exit code names the check; this line names the value
	 * it actually saw, so a red run ends the search instead of starting one. */
	mov	%ecx, chk(%rip)
	mov	%rax, got(%rip)
	lea	diag(%rip), %rdi
	lea	txt_pre(%rip), %rsi
	mov	$txt_pre_len, %ecx
	rep	movsb				/* "api2 check " */
	mov	chk(%rip), %eax
	call	put2
	mov	$0x20, %al
	stosb
	lea	txt_got(%rip), %rsi
	mov	$txt_got_len, %ecx
	rep	movsb				/* "got 0x" */
	mov	got(%rip), %rax
	call	put16
	mov	$13, %al
	stosb
	mov	$10, %al
	stosb
	lea	diag(%rip), %rdx
	mov	%rdi, %r8
	sub	%rdx, %r8			/* the length just built */
	mov	$1, %ecx			/* the console's handle */
	xor	%r9d, %r9d
	call	*iat+120(%rip)			/* WriteConsoleA */
	/* And the same numbers into this program's own data page, where the kernel can read them
	 * before the Cup is torn down: the check, the value, the stack pointer and the address the
	 * critical section was at. 0x8000002000 is this image's .data when loaded at its base. */
	lea	diag_out(%rip), %rdi
	mov	chk(%rip), %rax
	stosq
	mov	got(%rip), %rax
	stosq
	mov	%rsp, %rax
	stosq
	lea	0x40(%rsp), %rax
	stosq
	/* Slot 7 is the record's magic word: the kernel only believes this page as a record when
	 * it finds it, so a page that happens to hold a program's text is never read as a crash. */
	movq	$0x52454344, 24(%rdi)

	/* The exit code carries both: the check number in the low byte, the low byte of the value it
	 * saw in the next one. The kernel prints the code, so a red run says "check 1, got 0" in the
	 * boot log without needing a console. */
	mov	got(%rip), %eax
	and	$0xFF, %eax
	shl	$8, %eax
	mov	chk(%rip), %ecx
	and	$0xFF, %ecx
	or	%ecx, %eax
	mov	%eax, %ecx
	call	*iat+88(%rip)			/* ExitProcess(check | got << 8) */

/* AL = a number 0..99, written as two digits at RDI */
put2:
	movzbl	%al, %eax
	mov	$10, %ecx
	xor	%edx, %edx
	div	%ecx
	add	$0x30, %al
	stosb
	mov	%dl, %al
	add	$0x30, %al
	stosb
	ret

/* RAX written as 16 hex digits at RDI */
put16:
	mov	$16, %ecx
1:	rol	$4, %rax
	mov	%al, %dl
	and	$0x0F, %edx
	cmp	$10, %dl
	jb	2f
	add	$('a' - 10), %dl
	jmp	3f
2:	add	$0x30, %dl
3:	mov	%dl, (%rdi)
	inc	%rdi
	dec	%ecx
	jnz	1b
	ret

txt_pre:	.ascii "api2 check "
	.set txt_pre_len, . - txt_pre
txt_got:	.ascii "got 0x"
	.set txt_got_len, . - txt_got

	.section .data, "aw", @progbits
diag_out:	.quad 0
		.quad 0
		.quad 0
		.quad 0
chk:		.quad 0
got:		.quad 0
diag:		.space 64

	.text
str_abc:	.ascii "abc\0"
str_utf8:	.byte 0xC3, 0xA9, 0
