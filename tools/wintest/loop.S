/* SPDX-License-Identifier: Apache-2.0
 *
 * A windowed Win32 program with a message loop, in the shape a real one has:
 *
 *   WinMain: RegisterClassExW, CreateWindowExW, ShowWindow, UpdateWindow,
 *            then GetMessageW / TranslateMessage / DispatchMessageW until it returns 0,
 *            then ExitProcess(42).
 *   WndProc: WM_KEYDOWN counts keys and, on the third one, calls PostQuitMessage(7);
 *            WM_CLOSE posts quit; everything else goes to DefWindowProcW.
 *
 * The imports are called through the import address table the PE writer fills in:
 *   0 RegisterClassExW   1 CreateWindowExW   2 ShowWindow      3 UpdateWindow
 *   4 GetMessageW        5 TranslateMessage  6 DispatchMessageW 7 PostQuitMessage
 *   8 DefWindowProcW     (user32, the first table at RVA 0x2080)
 *   0 ExitProcess        (kernel32, the second table at RVA 0x2140)
 *
 * Two things this code has to get right, because it is real Windows code:
 *   - the Microsoft x64 convention: the first argument is RCX, and a caller leaves 32 bytes of
 *     shadow space above the return address, so RBX points at the frame and the shadow space
 *     below it is never used for data;
 *   - RSP is 16-byte aligned before every call.
 *
 * Everything is RIP-relative, so the image runs wherever the loader maps it. The code and its
 * data are one flat blob placed at RVA 0x1000; see tools/mkpexe2.py and tools/wintest/loop.ld.
  *
 * GetClientRect takes a window handle, NOT the device context BeginPaint returns. The DC is 1
 * and asking about it is asking about no window at all.
*/
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 192			/* the first table: user32 */
	.section .iat2, "aw", @progbits
	.globl iat2
iat2:	.space 192			/* the second table: gdi32 */
	.section .iat3, "aw", @progbits
	.globl iat3
iat3:	.space 192			/* the third table: kernel32 */

	.text
	.globl _start
_start:
	sub	$0x1B8, %rsp		/* 0x20 shadow space, then the frame; keeps RSP aligned */
	lea	0x20(%rsp), %rbx	/* RBX: the frame, clear of the shadow space */
	xor	%eax, %eax
	mov	%rax, 0x00(%rbx)
	mov	%rax, 0x08(%rbx)
	mov	%rax, 0x10(%rbx)
	mov	%rax, 0x18(%rbx)
	mov	%rax, 0x20(%rbx)
	mov	%rax, 0x28(%rbx)
	mov	%rax, 0x30(%rbx)
	mov	%rax, 0x38(%rbx)
	mov	%rax, 0x40(%rbx)
	mov	%rax, 0x48(%rbx)
	movl	$80, 0x00(%rbx)		/* WNDCLASSEXW.cbSize */
	lea	wndproc(%rip), %rax
	mov	%rax, 0x08(%rbx)	/* lpfnWndProc */
	lea	cls(%rip), %rax
	mov	%rax, 0x40(%rbx)	/* lpszClassName */
	mov	%rbx, %rcx
	call	*iat+0(%rip)		/* RegisterClassExW(&wndclass) */

	xor	%ecx, %ecx		/* exStyle */
	lea	cls(%rip), %rdx
	lea	title(%rip), %r8
	mov	$0x00CF0000, %r9d	/* WS_OVERLAPPEDWINDOW */
	movl	$40, 0x00(%rbx)		/* x: the stack arguments start above the shadow space */
	movl	$40, 0x08(%rbx)		/* y */
	movl	$420, 0x10(%rbx)	/* width */
	movl	$220, 0x18(%rbx)	/* height */
	xor	%eax, %eax
	mov	%rax, 0x20(%rbx)	/* parent */
	mov	%rax, 0x28(%rbx)	/* menu */
	mov	%rax, 0x30(%rbx)	/* instance */
	mov	%rax, 0x38(%rbx)	/* param */
	call	*iat+8(%rip)		/* CreateWindowExW */
	mov	%rax, hwnd(%rip)
	test	%rax, %rax
	jz	done

	mov	%rax, %rcx
	mov	$5, %edx		/* SW_SHOW */
	call	*iat+16(%rip)		/* ShowWindow */
	mov	hwnd(%rip), %rcx
	call	*iat+24(%rip)		/* UpdateWindow */

loop:
	lea	0x60(%rbx), %rcx	/* &msg */
	xor	%edx, %edx
	xor	%r8d, %r8d
	xor	%r9d, %r9d
	call	*iat+32(%rip)		/* GetMessageW */
	test	%eax, %eax
	jz	done
	lea	0x60(%rbx), %rcx
	call	*iat+40(%rip)		/* TranslateMessage */
	lea	0x60(%rbx), %rcx
	call	*iat+48(%rip)		/* DispatchMessageW */
	jmp	loop

done:
	mov	$42, %ecx
	call	*iat3+0(%rip)		/* ExitProcess(42): kernel32, the third table */
	hlt

wndproc:				/* (hwnd, msg, wParam, lParam) */
	sub	$0x28, %rsp		/* its own shadow space, and RSP aligned for the calls below */
	cmpl	$0x0100, %edx		/* WM_KEYDOWN */
	je	key
	cmpl	$0x0102, %edx		/* WM_CHAR */
	je	chr
	cmpl	$0x000F, %edx		/* WM_PAINT */
	je	paint
	cmpl	$0x0010, %edx		/* WM_CLOSE */
	je	close
	add	$0x28, %rsp
	jmp	*iat+64(%rip)		/* DefWindowProcW, as a tail call: the frame is gone */
key:
	incl	keys(%rip)
	cmpl	$3, keys(%rip)
	jne	ret0
	mov	$7, %ecx
	call	*iat+56(%rip)		/* PostQuitMessage(7) */
	jmp	ret0
chr:
	incl	chars(%rip)
ret0:
	add	$0x28, %rsp
	xor	%eax, %eax
	ret
paint:					/* the desktop is drawing this window: fill its client area */
	push	%rbx
	sub	$0x98, %rsp
	mov	%rcx, hwnd(%rip)
	lea	0x28(%rsp), %rdx	/* PAINTSTRUCT */
	call	*iat+72(%rip)		/* BeginPaint */
	mov	%rax, %rbx
	mov	hwnd(%rip), %rcx	/* the window, not the DC: GetClientRect answers about a window */
	lea	0x70(%rsp), %rdx	/* RECT */
	call	*iat+88(%rip)		/* GetClientRect */
	mov	%rbx, %rcx
	lea	0x70(%rsp), %rdx
	mov	$0x00FFFFFF, %r8d
	call	*iat+96(%rip)		/* FillRect */
	mov	%rbx, %rcx
	mov	$0x00204080, %edx	/* COLORREF: red 0x80, green 0x40, blue 0x20 */
	call	*iat+112(%rip)		/* SetTextColor */
	mov	$11, %eax
	mov	%rax, 0x20(%rsp)	/* the count: TextOutW's fifth argument */
	mov	%rbx, %rcx
	mov	$6, %edx
	mov	$8, %r8d
	lea	ptext(%rip), %r9
	call	*iat2+0(%rip)		/* gdi32!TextOutW(hdc, 6, 8, text, 11) */
	movslq	0x78(%rsp), %r9		/* right - 3 */
	sub	$3, %r9
	movslq	0x7C(%rsp), %rax	/* bottom - 3 */
	sub	$3, %rax
	mov	%rax, 0x20(%rsp)	/* Rectangle's fifth argument */
	mov	%rbx, %rcx
	mov	$2, %edx
	mov	$2, %r8d
	call	*iat2+8(%rip)		/* gdi32!Rectangle(hdc, 2, 2, right-3, bottom-3) */
	mov	hwnd(%rip), %rcx
	lea	0x28(%rsp), %rdx
	call	*iat+80(%rip)		/* EndPaint */
	add	$0x98, %rsp
	pop	%rbx
	add	$0x28, %rsp
	xor	%eax, %eax
	ret
close:
	xor	%ecx, %ecx
	call	*iat+56(%rip)		/* PostQuitMessage(0) */
	add	$0x28, %rsp
	xor	%eax, %eax
	ret

	.align	8
hwnd:	.quad	0
keys:	.long	0
chars:	.long	0
	.align	2
ptext:	.short	69,109,98,101,114,105,120,32,71,68,73,0	/* "Emberix GDI" */
	.align	2
cls:	.short	69,109,98,101,114,105,120,76,111,111,112,0	/* "EmberixLoop" */
title:	.short	69,109,98,101,114,105,120,32,76,111,111,112,0	/* "Emberix Loop" */
