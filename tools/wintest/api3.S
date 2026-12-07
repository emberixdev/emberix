/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix API test, third program: the paths, environment and version calls, which are what a C
 * runtime reads before it opens a file or prints anything. Called and checked the same way the
 * first two programs check memory, files and sync.
 *
 * Imports, in order (all kernel32):
 *   0 CompareStringA        1 CompareStringW          2 GetCurrentDirectoryA
 *   3 SetCurrentDirectoryA  4 GetFullPathNameA        5 GetFileAttributesA
 *   6 GetEnvironmentVariableA  7 ExpandEnvironmentStringsA  8 GetTempPathA
 *   9 GetWindowsDirectoryA  10 GetCommandLineA        11 GetVersionExA
 *   12 GetVersion           13 ExitProcess
 *   14 HeapAlloc            15 HeapFree             16 HeapSize
 *
 * The tree's paths are the tree's: the root is "/" and the separator is "/", so the checks
 * below expect "/" where a Windows program would expect "C:\". That is the personality's
 * contract, not an accident.
 *
 * Exit code 0 means every check passed; anything else is the number of the check that failed,
 * so a red run names itself.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 192

	.text
	.globl _start
_start:
	sub	$0x200, %rsp		/* 0x20 shadow, then the buffers the calls fill */
	and	$-16, %rsp		/* the ABI wants 16-byte alignment before a call, and the
					 * program's stack arrives with whatever the loader had */

	/* ---- CompareStringA/W: 1 less, 2 equal, 3 greater ---- */

	/* "abc" against "abd", counted, so the third character decides */
	xor	%ecx, %ecx
	xor	%edx, %edx
	lea	str_abc(%rip), %r8
	mov	$3, %r9d
	lea	str_abd(%rip), %rax
	mov	%rax, 0x20(%rsp)
	movl	$3, 0x28(%rsp)
	call	*iat+0(%rip)
	cmp	$1, %rax
	mov	$1, %ecx
	jne	fail

	/* the same string twice, with -1 meaning NUL-terminated */
	xor	%ecx, %ecx
	xor	%edx, %edx
	lea	str_abc(%rip), %r8
	mov	$-1, %r9
	lea	str_abc(%rip), %rax
	mov	%rax, 0x20(%rsp)
	movl	$0xFFFFFFFF, 0x28(%rsp)
	call	*iat+0(%rip)
	cmp	$2, %rax
	mov	$2, %ecx
	jne	fail

	/* and with NORM_IGNORECASE, "ABC" equals "abc" */
	xor	%ecx, %ecx
	mov	$1, %edx
	lea	str_ABC(%rip), %r8
	mov	$-1, %r9
	lea	str_abc(%rip), %rax
	mov	%rax, 0x20(%rsp)
	movl	$0xFFFFFFFF, 0x28(%rsp)
	call	*iat+0(%rip)
	cmp	$2, %rax
	mov	$3, %ecx
	jne	fail

	/* the wide version: "b" is greater than "a" */
	xor	%ecx, %ecx
	xor	%edx, %edx
	lea	w_b(%rip), %r8
	mov	$1, %r9d
	lea	w_a(%rip), %rax
	mov	%rax, 0x20(%rsp)
	movl	$1, 0x28(%rsp)
	call	*iat+8(%rip)
	cmp	$3, %rax
	mov	$4, %ecx
	jne	fail

	/* ---- the current directory starts at the root, and stays where it is put ---- */

	lea	0x40(%rsp), %rcx
	mov	$64, %edx
	call	*iat+16(%rip)
	cmp	$1, %rax		/* "/" is one character */
	mov	$5, %ecx
	jne	fail
	cmpb	$0x2F, 0x40(%rsp)	/* '/' */
	mov	$6, %ecx
	jne	fail
	cmpb	$0, 0x41(%rsp)
	mov	$7, %ecx
	jne	fail

	/* ".." at the root is the root: it must not walk off it */
	lea	str_rootdotdot(%rip), %rcx
	call	*iat+24(%rip)
	cmp	$1, %rax
	mov	$8, %ecx
	jne	fail
	lea	0x40(%rsp), %rcx
	mov	$64, %edx
	call	*iat+16(%rip)
	cmp	$1, %rax
	mov	$9, %ecx
	jne	fail
	cmpb	$0x2F, 0x40(%rsp)
	mov	$10, %ecx
	jne	fail

	/* ---- a relative name resolved against it, and where the file name starts ---- */

	lea	str_xtxt(%rip), %rcx
	mov	$64, %edx
	lea	0x90(%rsp), %r8
	lea	0x180(%rsp), %r9
	call	*iat+32(%rip)
	cmp	$6, %rax		/* "/x.txt" */
	mov	$11, %ecx
	jne	fail
	cmpl	$0x742E782F, 0x90(%rsp)	/* '/x.t' in the first four bytes */
	mov	$12, %ecx
	jne	fail
	mov	0x180(%rsp), %rax	/* the file part points at the "x" */
	lea	0x91(%rsp), %rdx
	cmp	%rdx, %rax
	mov	$13, %ecx
	jne	fail

	/* ---- attributes: the root is a directory, a name that is not there is INVALID ---- */

	lea	str_root(%rip), %rcx
	call	*iat+40(%rip)
	cmp	$0x10, %rax		/* FILE_ATTRIBUTE_DIRECTORY */
	mov	$14, %ecx
	jne	fail

	lea	str_nope(%rip), %rcx
	call	*iat+40(%rip)
	cmp	$0xFFFFFFFF, %eax	/* INVALID_FILE_ATTRIBUTES */
	mov	$15, %ecx
	jne	fail

	/* ---- the environment, and %NAME% expanded from it ---- */

	lea	str_windir(%rip), %rcx
	lea	0x40(%rsp), %rdx
	mov	$64, %r8d
	call	*iat+48(%rip)
	cmp	$8, %rax		/* "/Windows" */
	mov	$16, %ecx
	jne	fail
	cmpl	$0x6E69572F, 0x40(%rsp)	/* '/' 'W' 'i' 'n' */
	mov	$17, %ecx
	jne	fail
	cmpb	$0x73, 0x47(%rsp)	/* 's' at the end */
	mov	$18, %ecx
	jne	fail

	lea	str_expand(%rip), %rcx
	lea	0x90(%rsp), %rdx
	mov	$64, %r8d
	call	*iat+56(%rip)
	cmp	$11, %rax		/* "/Windows\x" */
	mov	$19, %ecx
	jne	fail
	cmpl	$0x6E69572F, 0x90(%rsp)
	mov	$20, %ecx
	jne	fail
	cmpb	$0x5C, 0x98(%rsp)	/* the backslash the program wrote itself */
	mov	$21, %ecx
	jne	fail

	/* ---- the two fixed directories ---- */

	lea	0x40(%rsp), %rcx
	mov	$64, %edx
	call	*iat+64(%rip)
	cmp	$6, %rax		/* "/Temp/" and the trailing separator */
	mov	$22, %ecx
	jne	fail
	cmpl	$0x6D65542F, 0x40(%rsp)	/* '/' 'T' 'e' 'm' */
	mov	$23, %ecx
	jne	fail
	cmpb	$0x2F, 0x45(%rsp)
	mov	$24, %ecx
	jne	fail

	lea	0x40(%rsp), %rcx
	mov	$64, %edx
	call	*iat+72(%rip)
	cmp	$8, %rax
	mov	$25, %ecx
	jne	fail
	cmpb	$0x73, 0x47(%rsp)	/* 's' */
	mov	$26, %ecx
	jne	fail

	/* ---- no command line was given, and the answer says so rather than inventing one ---- */

	call	*iat+80(%rip)
	test	%rax, %rax
	mov	$27, %ecx
	je	fail
	cmpb	$0, (%rax)
	mov	$28, %ecx
	jne	fail

	/* ---- the version, out of the one table every version path reads ---- */

	movl	$148, 0xE0(%rsp)	/* sizeof(OSVERSIONINFOA) */
	lea	0xE0(%rsp), %rcx
	call	*iat+88(%rip)
	cmp	$1, %rax
	mov	$29, %ecx
	jne	fail
	cmpl	$2, 0xF0(%rsp)		/* VER_PLATFORM_WIN32_NT */
	mov	$30, %ecx
	jne	fail

	/* and the packed GetVersion agrees with it: one table, two ways of asking */
	call	*iat+96(%rip)
	mov	%eax, %edx
	movzbl	%dl, %ecx
	cmpl	0xE4(%rsp), %ecx	/* major */
	mov	$31, %ecx
	jne	fail
	mov	%edx, %ecx
	shrl	$8, %ecx
	and	$0xFF, %ecx
	cmpl	0xE8(%rsp), %ecx	/* minor */
	mov	$32, %ecx
	jne	fail
	mov	%edx, %ecx
	shrl	$16, %ecx
	cmpl	0xEC(%rsp), %ecx	/* build */
	mov	$33, %ecx
	jne	fail

	xor	%ecx, %ecx
	/* ---- the heap: a block in the program's own space, and a free that refuses ----
	 * A pointer the gate hands back has to be one the program can write to, so the block must
	 * live in this Cup's address space. And a free that names a block twice, or names nothing
	 * this heap gave out, must fail rather than corrupt the table that describes the others. */
	mov	$0, %rcx
	xor	%edx, %edx
	mov	$64, %r8d
	call	*iat+112(%rip)			/* HeapAlloc(0, 0, 64) */
	test	%rax, %rax
	mov	$34, %ecx
	je	fail
	mov	%rax, p1(%rip)
	movb	$0x41, (%rax)
	movb	$0x41, 63(%rax)
	movzbl	63(%rax), %eax
	cmp	$0x41, %eax
	mov	$35, %ecx
	jne	fail
	mov	$0, %rcx
	xor	%edx, %edx
	mov	p1(%rip), %r8
	call	*iat+128(%rip)			/* HeapSize(0, 0, p) */
	cmp	$64, %rax
	mov	$36, %ecx
	jne	fail
	mov	$0, %rcx
	mov	$8, %edx			/* HEAP_ZERO_MEMORY */
	mov	$32, %r8d
	call	*iat+112(%rip)
	test	%rax, %rax
	mov	$37, %ecx
	je	fail
	mov	%rax, p2(%rip)
	cmpq	$0, (%rax)
	mov	$37, %ecx
	jne	fail
	cmpq	$0, 24(%rax)
	mov	$37, %ecx
	jne	fail
	mov	$0, %rcx
	xor	%edx, %edx
	mov	p1(%rip), %r8
	call	*iat+120(%rip)			/* HeapFree(0, 0, p1) */
	test	%rax, %rax
	mov	$38, %ecx
	je	fail
	mov	$0, %rcx
	xor	%edx, %edx
	mov	p1(%rip), %r8
	call	*iat+120(%rip)			/* the same block twice: refused */
	test	%rax, %rax
	mov	$39, %ecx
	jne	fail
	mov	$0, %rcx
	xor	%edx, %edx
	mov	$64, %r8d
	call	*iat+112(%rip)			/* and the block comes back */
	cmp	p1(%rip), %rax
	mov	$40, %ecx
	jne	fail

	xor	%ecx, %ecx
	call	*iat+104(%rip)		/* ExitProcess(0) */
fail:
	call	*iat+104(%rip)		/* ExitProcess(the number of the check) */

	.section .data, "aw", @progbits
	.globl p1, p2
p1:	.quad 0
p2:	.quad 0

	.section .text
str_abc:	.ascii "abc\0"
str_abd:	.ascii "abd\0"
str_ABC:	.ascii "ABC\0"
str_root:	.ascii "/\0"
str_rootdotdot:	.ascii "/..\0"
str_xtxt:	.ascii "x.txt\0"
str_nope:	.ascii "/nope.txt\0"
str_windir:	.ascii "windir\0"
str_expand:	.ascii "%windir%\\x\0"
w_a:		.short 0x0061
w_b:		.short 0x0062
