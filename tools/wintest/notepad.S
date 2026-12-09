/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix Notepad: a Win32 text editor in the shape of the real one, in the same hand-written
 * assembly as loop.S because there is no C compiler that targets this image.
 *
 *   WinMain: RegisterClassExW, CreateMenu + three AppendMenuW items + SetMenu, CreateWindowExW,
 *            ShowWindow, UpdateWindow, then GetMessageW / TranslateMessage / DispatchMessageW.
 *   WndProc: WM_CHAR appends to the buffer (Backspace deletes, Return starts a line),
 *            WM_PAINT draws every line with TextOutW and a caret with FillRect,
 *            WM_COMMAND from the menu bar runs New (clear) and Exit (quit).
 *
 * Imports, in the order tools/mkpexe2.py is given them:
 *   user32  0 RegisterClassExW  1 CreateWindowExW  2 ShowWindow      3 UpdateWindow
 *           4 GetMessageW       5 TranslateMessage 6 DispatchMessageW 7 PostQuitMessage
 *           8 DefWindowProcW    9 BeginPaint       10 EndPaint        11 GetClientRect
 *           12 FillRect         13 InvalidateRect  14 SetTextColor    15 SetBkColor
 *           16 CreateMenu       17 AppendMenuW     18 SetMenu
 *   gdi32   0 TextOutW  1 Rectangle  2 CreateSolidBrush  3 DeleteObject
 *   kernel32 0 ExitProcess
  *
 * GetClientRect takes a window handle, NOT the device context BeginPaint returns. The DC is 1
 * and asking about it is asking about no window at all.
*/
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 192
	.section .iat2, "aw", @progbits
	.globl iat2
iat2:	.space 192
	.section .iat3, "aw", @progbits
	.globl iat3
iat3:	.space 192

	.text
	.globl _start
_start:
	sub	$0x1B8, %rsp		/* 0x20 shadow space, then the frame */
	lea	0x20(%rsp), %rbx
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
	call	*iat+0(%rip)		/* RegisterClassExW */

	xor	%ecx, %ecx
	lea	cls(%rip), %rdx
	lea	title(%rip), %r8
	mov	$0x00CF0000, %r9d	/* WS_OVERLAPPEDWINDOW */
	movl	$40, 0x00(%rbx)
	movl	$40, 0x08(%rbx)
	movl	$470, 0x10(%rbx)
	movl	$300, 0x18(%rbx)
	xor	%eax, %eax
	mov	%rax, 0x20(%rbx)
	mov	%rax, 0x28(%rbx)
	mov	%rax, 0x30(%rbx)
	mov	%rax, 0x38(%rbx)
	call	*iat+8(%rip)		/* CreateWindowExW */
	mov	%rax, hwnd(%rip)
	test	%rax, %rax
	jz	done

	/* the menu bar: New, Save, Exit, the three items a Notepad-class program has */
	call	*iat+128(%rip)		/* CreateMenu */
	mov	%rax, menu(%rip)
	test	%rax, %rax
	jz	nomenu
	mov	%rax, %rcx
	xor	%edx, %edx		/* MF_STRING */
	mov	$101, %r8d
	lea	item_new(%rip), %r9
	call	*iat+136(%rip)		/* AppendMenuW(menu, 0, 101, "New") */
	mov	menu(%rip), %rcx
	xor	%edx, %edx
	mov	$102, %r8d
	lea	item_save(%rip), %r9
	call	*iat+136(%rip)		/* Save */
	mov	menu(%rip), %rcx
	xor	%edx, %edx
	mov	$103, %r8d
	lea	item_exit(%rip), %r9
	call	*iat+136(%rip)		/* Exit */
	mov	hwnd(%rip), %rcx
	mov	menu(%rip), %rdx
	call	*iat+144(%rip)		/* SetMenu(hwnd, menu) */
nomenu:
	mov	hwnd(%rip), %rcx
	mov	$5, %edx
	call	*iat+16(%rip)		/* ShowWindow */
	mov	hwnd(%rip), %rcx
	call	*iat+24(%rip)		/* UpdateWindow */

loop:
	lea	0x60(%rbx), %rcx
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
	mov	$0, %ecx
	call	*iat3+0(%rip)		/* ExitProcess(0) */
	hlt

wndproc:				/* (hwnd, msg, wParam, lParam) */
	sub	$0x28, %rsp
	cmpl	$0x0102, %edx		/* WM_CHAR */
	je	chr
	cmpl	$0x0111, %edx		/* WM_COMMAND */
	je	cmd
	cmpl	$0x000F, %edx		/* WM_PAINT */
	je	paint
	cmpl	$0x0010, %edx		/* WM_CLOSE */
	je	close
	add	$0x28, %rsp
	jmp	*iat+64(%rip)		/* DefWindowProcW */
chr:					/* the character is in R8D */
	mov	n(%rip), %eax
	cmp	$8, %r8d
	je	back
	cmp	$13, %r8d
	je	newline
	cmp	$32, %r8d
	jb	ret0
	cmp	$126, %r8d
	ja	ret0
	cmp	$1023, %eax
	jae	redraw
	lea	buf(%rip), %rcx
	mov	%r8d, (%rcx,%rax,2)
	inc	%eax
	mov	%eax, n(%rip)
	jmp	redraw
newline:
	cmp	$1023, %eax
	jae	redraw
	lea	buf(%rip), %rcx
	movw	$10, (%rcx,%rax,2)
	inc	%eax
	mov	%eax, n(%rip)
	jmp	redraw
back:
	test	%eax, %eax
	jz	ret0
	dec	%eax
	mov	%eax, n(%rip)
redraw:
	mov	hwnd(%rip), %rcx
	xor	%edx, %edx
	mov	$1, %r8d
	call	*iat+104(%rip)		/* InvalidateRect(hwnd, 0, TRUE) */
ret0:
	add	$0x28, %rsp
	xor	%eax, %eax
	ret
cmd:					/* the command id is in R8D */
	cmp	$103, %r8d
	je	quit
	cmp	$101, %r8d
	je	clear
	jmp	ret0
quit:
	xor	%ecx, %ecx
	call	*iat+56(%rip)		/* PostQuitMessage(0) */
	jmp	ret0
clear:
	movl	$0, n(%rip)
	jmp	redraw
close:
	xor	%ecx, %ecx
	call	*iat+56(%rip)
	add	$0x28, %rsp
	xor	%eax, %eax
	ret

paint:
	push	%rbx
	sub	$0x98, %rsp
	mov	%rcx, 0x80(%rsp)	/* the window, kept: GetClientRect answers about a window, not a DC */
	lea	0x28(%rsp), %rdx
	call	*iat+72(%rip)
	mov	%rax, %rbx
	mov	0x80(%rsp), %rcx
	lea	0x70(%rsp), %rdx
	call	*iat+88(%rip)
	mov	%rbx, %rcx
	lea	0x70(%rsp), %rdx
	mov	$0x00FFFFFF, %r8d
	call	*iat+96(%rip)
	mov	%rbx, %rcx
	mov	$0x00202020, %edx
	call	*iat+112(%rip)
	lea	buf(%rip), %rax
	mov	%rax, 0x80(%rsp)
	mov	n(%rip), %eax
	mov	%rax, 0x88(%rsp)
	movq	$0, 0x90(%rsp)
line:
	mov	0x88(%rsp), %rax
	test	%rax, %rax
	jz	caret
	mov	0x80(%rsp), %rcx
scan:
	test	%rax, %rax
	jz	have_end
	cmpw	$10, (%rcx)
	je	have_end
	add	$2, %rcx
	dec	%rax
	jmp	scan
have_end:
	mov	%rcx, 0x70(%rsp)
	mov	%rcx, %rax
	sub	0x80(%rsp), %rax
	shr	$1, %rax
	mov	%rax, 0x20(%rsp)
	mov	%rbx, %rcx
	mov	$8, %edx
	mov	0x90(%rsp), %r8
	imul	$18, %r8, %r8
	add	$8, %r8
	mov	0x80(%rsp), %r9
	call	*iat2+0(%rip)
	mov	0x70(%rsp), %rdx
	mov	%rdx, %rax
	sub	0x80(%rsp), %rax
	shr	$1, %rax
	sub	%rax, 0x88(%rsp)
	mov	%rdx, 0x80(%rsp)
	incq	0x90(%rsp)
	mov	0x88(%rsp), %rax
	test	%rax, %rax
	jz	caret
	cmpw	$10, (%rdx)
	jne	line
	add	$2, %rdx
	mov	%rdx, 0x80(%rsp)
	decq	0x88(%rsp)
	jmp	line
caret:
	mov	0x90(%rsp), %rax
	imul	$18, %rax, %rax
	add	$10, %rax
	movl	$8, 0x70(%rsp)
	mov	%eax, 0x74(%rsp)
	movl	$10, 0x78(%rsp)
	add	$14, %eax
	mov	%eax, 0x7C(%rsp)
	mov	%rbx, %rcx
	lea	0x70(%rsp), %rdx
	mov	$0x00202020, %r8d
	call	*iat+96(%rip)
	mov	hwnd(%rip), %rcx
	lea	0x28(%rsp), %rdx
	call	*iat+80(%rip)
	add	$0x98, %rsp
	pop	%rbx
	add	$0x28, %rsp
	xor	%eax, %eax
	ret

	.section .data
	.align	8
hwnd:	.quad	0
menu:	.quad	0
n:	.long	0
	.align	2
cls:	.short	69,109,98,101,114,105,120,78,111,116,101,112,97,100,0
title:	.short	69,109,98,101,114,105,120,32,78,111,116,101,112,97,100,0
item_new:	.short	78,101,119,0
item_save:	.short	83,97,118,101,0
item_exit:	.short	69,120,105,116,0

	.align	2
buf:	.space	2048
