/* SPDX-License-Identifier: Apache-2.0
 *
 * Emberix Registry Editor: the settings store in a window, in the shape regedit has.
 *
 *   the tree on the left     one row per key path in the store, the selected one lit
 *   the values on the right  one row per value under that path, "Name = value"
 *   a click                  picks a path on the left, or a value on the right
 *   typing                   starts a new value for the picked name; Enter writes it
 *   Backspace                takes a character back; Escape drops the edit; Tab swaps panes
 *
 * The window is a program's, like any other: it draws in its own client area and the desktop
 * composes it. The store is reached with the same Spark calls reg.exe uses - setting.list (28),
 * setting.get (26), setting.set (27) - so there is one path to the store and not two. A write goes
 * out to the volume when setting.set returns, because the kernel saves the hive on a set, so the
 * value a person types here is a value the next boot finds.
 *
 * Keys arrive as WM_CHAR (the window manager sends characters, and Backspace and Return are
 * characters), which is why the rows are picked with the mouse and not with Up and Down: there is
 * no WM_KEYDOWN in this window manager to carry an arrow. That is a real limitation and it is
 * named here rather than worked around with letters standing in for arrows.
 *
 * Imports, in the order tools/mkpexe2.py is given them:
 *   user32  0 RegisterClassExW  1 CreateWindowExW  2 ShowWindow      3 UpdateWindow
 *           4 GetMessageW       5 TranslateMessage 6 DispatchMessageW 7 PostQuitMessage
 *           8 DefWindowProcW    9 BeginPaint       10 EndPaint        11 GetClientRect
 *           12 FillRect         13 InvalidateRect  14 SetTextColor    15 SetBkColor
 *   gdi32   0 TextOutW
 *   kernel32 0 Sleep  1 ExitProcess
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
	and	$-16, %rsp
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
	movl	$36, 0x00(%rbx)		/* x */
	movl	$36, 0x08(%rbx)		/* y */
	movl	$470, 0x10(%rbx)	/* width */
	movl	$300, 0x18(%rbx)	/* height */
	xor	%eax, %eax
	mov	%rax, 0x20(%rbx)
	mov	%rax, 0x28(%rbx)
	mov	%rax, 0x30(%rbx)
	mov	%rax, 0x38(%rbx)
	call	*iat+8(%rip)		/* CreateWindowExW */
	mov	%rax, hwnd(%rip)
	test	%rax, %rax
	jz	done

	call	load_store		/* the store, before the first paint */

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
	jnz	loop_got
	/* A window manager with no message for the window is not a reason to stop being a
	 * program: a window that vanishes when nothing is happening is not a window. It waits,
	 * and the window stays until its Cup ends. */
	mov	$20, %ecx
	call	*iat3+0(%rip)		/* Sleep(20) */
	jmp	loop
loop_got:
	lea	0x60(%rbx), %rcx
	call	*iat+40(%rip)		/* TranslateMessage */
	lea	0x60(%rbx), %rcx
	call	*iat+48(%rip)		/* DispatchMessageW */
	jmp	loop

done:
	mov	$0, %ecx
	call	*iat3+8(%rip)		/* ExitProcess(0) */
	hlt

/* ---- the window procedure: (hwnd, msg, wParam, lParam) in rcx, rdx, r8, r9 ---- */
wndproc:
	push	%rbx
	push	%r12
	push	%r13
	push	%r14
	push	%r15
	sub	$0x30, %rsp
	cmpl	$0x0201, %edx		/* WM_LBUTTONDOWN */
	je	click
	cmpl	$0x0102, %edx		/* WM_CHAR */
	je	chr
	cmpl	$0x000F, %edx		/* WM_PAINT */
	je	paint
	cmpl	$0x0010, %edx		/* WM_CLOSE */
	je	close
	add	$0x30, %rsp
	pop	%r15
	pop	%r14
	pop	%r13
	pop	%r12
	pop	%rbx
	jmp	*iat+64(%rip)		/* DefWindowProcW */
wp_ret0:
	add	$0x30, %rsp
	pop	%r15
	pop	%r14
	pop	%r13
	pop	%r12
	pop	%rbx
	xor	%eax, %eax
	ret
close:
	xor	%ecx, %ecx
	call	*iat+56(%rip)		/* PostQuitMessage(0) */
	jmp	wp_ret0

redraw:
	mov	hwnd(%rip), %rcx
	xor	%edx, %edx
	mov	$1, %r8d
	call	*iat+104(%rip)		/* InvalidateRect(hwnd, 0, TRUE) */
	jmp	wp_ret0

/* ---- a click: pick a path on the left, a value on the right ---- */
click:					/* the point is in r9: x low word, y high word */
	mov	%r9, %rax
	movzwl	%ax, %r10d		/* x */
	shr	$16, %rax
	movzwl	%ax, %r11d		/* y */
	mov	%r11d, %eax
	subl	$6, %eax
	js	wp_ret0
	xor	%edx, %edx
	mov	$18, %ecx
	div	%ecx			/* eax = the row the pointer is over */
	cmpl	$184, %r10d
	jae	click_value
	cmp	npaths(%rip), %eax
	jae	wp_ret0
	mov	%eax, selpath(%rip)
	movl	$0, selval(%rip)
	movl	$0, pane(%rip)
	movl	$0, editing(%rip)
	jmp	redraw
click_value:
	mov	%eax, %r12d		/* the row the person pointed at */
	movl	selpath(%rip), %eax
	imul	$176, %rax, %rax
	lea	paths(%rip), %rsi
	add	%rax, %rsi
	xor	%r13, %r13		/* row index */
	xor	%r14, %r14		/* how many of them are under this path */
cv_loop:
	cmpl	nrows(%rip), %r13d
	jae	wp_ret0
	mov	%r13, %rax
	imul	$232, %rax, %rax
	lea	rows(%rip), %rdi
	add	%rax, %rdi
	call	row_matches
	test	%eax, %eax
	jz	cv_next
	cmp	%r14d, %r12d
	je	cv_hit
	inc	%r14
cv_next:
	inc	%r13
	jmp	cv_loop
cv_hit:
	mov	%r14d, selval(%rip)
	movl	$1, pane(%rip)
	movl	$0, editing(%rip)
	jmp	redraw

/* ---- a character ---- */
chr:					/* the character is in r8d */
	cmp	$13, %r8d		/* Return: write it */
	je	commit
	cmp	$8, %r8d		/* Backspace */
	je	chr_back
	cmp	$27, %r8d		/* Escape: drop the edit */
	je	chr_cancel
	cmp	$9, %r8d		/* Tab: the other pane */
	je	chr_tab
	cmp	$32, %r8d
	jb	wp_ret0
	cmp	$126, %r8d
	ja	wp_ret0
	cmpl	$0, editing(%rip)
	jne	chr_add
	/* the first keystroke starts a new value: what is there stays on the screen until then */
	movl	$1, editing(%rip)
	movl	$0, editlen(%rip)
	movb	$0, editbuf(%rip)
chr_add:
	mov	editlen(%rip), %eax
	cmp	$30, %eax
	jae	redraw
	lea	editbuf(%rip), %rcx
	mov	%r8b, (%rcx,%rax)
	inc	%eax
	mov	%eax, editlen(%rip)
	movb	$0, (%rcx,%rax)
	movl	$0, statuscode(%rip)
	jmp	redraw
chr_back:
	cmpl	$0, editing(%rip)
	je	wp_ret0
	mov	editlen(%rip), %eax
	test	%eax, %eax
	jz	chr_cancel
	dec	%eax
	mov	%eax, editlen(%rip)
	lea	editbuf(%rip), %rcx
	movb	$0, (%rcx,%rax)
	jmp	redraw
chr_cancel:
	movl	$0, editing(%rip)
	movl	$0, editlen(%rip)
	movb	$0, editbuf(%rip)
	movl	$0, statuscode(%rip)
	jmp	redraw
chr_tab:
	mov	pane(%rip), %eax
	xor	$1, %eax
	mov	%eax, pane(%rip)
	jmp	redraw

/* ---- Return: write the typed value to the picked name, through setting.set ---- */
commit:
	cmpl	$0, editing(%rip)
	je	wp_ret0
	movl	selpath(%rip), %eax
	imul	$176, %rax, %rax
	lea	paths(%rip), %rsi
	add	%rax, %rsi
	xor	%r13, %r13
	xor	%r14, %r14
cm_loop:
	cmpl	nrows(%rip), %r13d
	jae	wp_ret0
	mov	%r13, %rax
	imul	$232, %rax, %rax
	lea	rows(%rip), %rdi
	add	%rax, %rdi
	mov	%rdi, %r15
	call	row_matches
	test	%eax, %eax
	jz	cm_next
	mov	selval(%rip), %eax
	cmp	%r14d, %eax
	je	cm_write
	inc	%r14
cm_next:
	inc	%r13
	jmp	cm_loop
cm_write:
	lea	8(%r15), %rdi		/* the key: path and name, as the store spells it */
	lea	editbuf(%rip), %rsi
	mov	(%r15), %rdx		/* the type it already had: 1 a number, 2 words */
	mov	$27, %eax		/* setting.set */
	syscall
	mov	%rax, statuscode(%rip)
	movl	$0, editing(%rip)
	movl	$0, editlen(%rip)
	movb	$0, editbuf(%rip)
	call	load_store
	/* the store may have fewer paths after a write that failed; keep the selection real */
	mov	npaths(%rip), %eax
	test	%eax, %eax
	jz	cm_zero
	dec	%eax
	cmp	selpath(%rip), %eax
	jae	redraw
	mov	%eax, selpath(%rip)
	jmp	redraw
cm_zero:
	movl	$0, selpath(%rip)
	movl	$0, selval(%rip)
	jmp	redraw

/* ---- paint ---- */
paint:
	sub	$0xA0, %rsp
	lea	0x28(%rsp), %rdx
	call	*iat+72(%rip)		/* BeginPaint(hwnd, &ps) */
	mov	%rax, %rbx		/* the device context */
	mov	hwnd(%rip), %rcx
	lea	0x70(%rsp), %rdx
	call	*iat+88(%rip)		/* GetClientRect(hwnd, &rc) */
	mov	0x7C(%rsp), %rax	/* rc.bottom */
	mov	%rax, 0x80(%rsp)
	mov	0x78(%rsp), %r14	/* rc.right */

	mov	%rbx, %rcx
	lea	0x70(%rsp), %rdx
	mov	$0x00FFFFFF, %r8d
	call	*iat+96(%rip)		/* FillRect(white): the whole client */
	mov	%rbx, %rcx
	mov	$0x00FFFFFF, %edx
	call	*iat+120(%rip)		/* SetBkColor */
	mov	%rbx, %rcx
	mov	$0x00000000, %edx
	call	*iat+112(%rip)		/* SetTextColor */

	/* ---- the tree, on the left ---- */
	movq	$0, 0x88(%rsp)
pt_tree:
	mov	0x88(%rsp), %rax
	cmpl	npaths(%rip), %eax
	jae	pt_divider
	mov	%rax, %r8
	imul	$18, %r8, %r8
	add	$6, %r8
	mov	selpath(%rip), %ecx
	cmp	%eax, %ecx
	jne	pt_tree_text
	movl	$0, 0x70(%rsp)
	mov	%r8d, %ecx
	sub	$3, %ecx
	movl	%ecx, 0x74(%rsp)
	movl	$182, 0x78(%rsp)
	mov	%r8d, %ecx
	add	$15, %ecx
	movl	%ecx, 0x7C(%rsp)
	mov	%rbx, %rcx
	lea	0x70(%rsp), %rdx
	mov	$0x00C8D0DC, %r8d
	call	*iat+96(%rip)		/* the selected path, lit */
pt_tree_text:
	mov	0x88(%rsp), %rax
	imul	$176, %rax, %rax
	lea	paths(%rip), %rsi
	add	%rax, %rsi
	lea	wbuf(%rip), %rdi
	mov	$90, %edx
	call	widen
	mov	$21, %ecx		/* the tree column: 184 px wide, the text starts at 8 */
	call	fit
	mov	%rax, 0x20(%rsp)	/* the fifth argument: how many characters */
	mov	%rbx, %rcx
	mov	$8, %edx
	mov	0x88(%rsp), %r8
	imul	$18, %r8, %r8
	add	$6, %r8
	lea	wbuf(%rip), %r9
	call	*iat2+0(%rip)		/* TextOutW */
	incq	0x88(%rsp)
	jmp	pt_tree

pt_divider:
	movl	$184, 0x70(%rsp)
	movl	$0, 0x74(%rsp)
	movl	$187, 0x78(%rsp)
	mov	0x80(%rsp), %eax
	movl	%eax, 0x7C(%rsp)
	mov	%rbx, %rcx
	lea	0x70(%rsp), %rdx
	mov	$0x00808080, %r8d
	call	*iat+96(%rip)

	/* ---- the values under the selected path, on the right ---- */
	movq	$0, 0x88(%rsp)		/* the row in the store */
	movq	$0, 0x90(%rsp)		/* how many of them have been drawn */
pt_vals:
	mov	0x88(%rsp), %rax
	cmpl	nrows(%rip), %eax
	jae	pt_status
	imul	$232, %rax, %rax
	lea	rows(%rip), %rdi
	add	%rax, %rdi
	mov	%rdi, 0x98(%rsp)	/* the row, for build_line */
	movl	selpath(%rip), %eax
	imul	$176, %rax, %rax
	lea	paths(%rip), %rsi
	add	%rax, %rsi
	call	row_matches
	test	%eax, %eax
	jz	pt_val_next
	mov	0x98(%rsp), %rdi
	call	build_line		/* "Name = value" into line */
	cmpl	$1, pane(%rip)
	jne	pt_val_text
	mov	0x90(%rsp), %rax
	cmpl	selval(%rip), %eax
	jne	pt_val_text
	movl	$188, 0x70(%rsp)
	mov	0x90(%rsp), %r8
	imul	$18, %r8, %r8
	add	$3, %r8
	movl	%r8d, 0x74(%rsp)
	mov	%r14d, 0x78(%rsp)
	add	$15, %r8
	movl	%r8d, 0x7C(%rsp)
	mov	%rbx, %rcx
	lea	0x70(%rsp), %rdx
	mov	$0x00C8D0DC, %r8d
	call	*iat+96(%rip)		/* the selected value, lit */
pt_val_text:
	lea	line(%rip), %rsi
	lea	wbuf(%rip), %rdi
	mov	$90, %edx
	call	widen
	mov	%rax, 0x20(%rsp)
	mov	%rbx, %rcx
	mov	$196, %edx
	mov	0x90(%rsp), %r8
	imul	$18, %r8, %r8
	add	$6, %r8
	lea	wbuf(%rip), %r9
	call	*iat2+0(%rip)		/* TextOutW */
	incq	0x90(%rsp)
pt_val_next:
	incq	0x88(%rsp)
	jmp	pt_vals

	/* ---- the line at the bottom says what will happen ---- */
pt_status:
	mov	0x80(%rsp), %r8
	sub	$20, %r8
	cmpl	$0, editing(%rip)
	je	pt_status_code
	lea	editing_txt(%rip), %rsi
	lea	line(%rip), %rdi
	xor	%ecx, %ecx
pt_copy_edit:
	movzbl	(%rsi,%rcx), %eax
	test	%al, %al
	jz	pt_edit_buf
	mov	%al, (%rdi,%rcx)
	inc	%rcx
	jmp	pt_copy_edit
pt_edit_buf:
	lea	editbuf(%rip), %rsi
	xor	%rdx, %rdx
pt_copy_val:
	movzbl	(%rsi,%rdx), %eax
	test	%al, %al
	jz	pt_edit_end
	mov	%al, (%rdi,%rcx)
	inc	%rcx
	inc	%rdx
	jmp	pt_copy_val
pt_edit_end:
	movb	$0, (%rdi,%rcx)
	jmp	pt_status_draw
pt_status_code:
	mov	statuscode(%rip), %eax
	test	%eax, %eax
	jz	pt_status_hint
	lea	refused_txt(%rip), %rsi
	lea	line(%rip), %rdi
	xor	%ecx, %ecx
pt_copy_ref:
	movzbl	(%rsi,%rcx), %eax
	test	%al, %al
	jz	pt_ref_num
	mov	%al, (%rdi,%rcx)
	inc	%rcx
	jmp	pt_copy_ref
pt_ref_num:
	lea	(%rdi,%rcx), %rdi
	mov	statuscode(%rip), %rsi
	call	put_dec
	jmp	pt_status_draw
pt_status_hint:
	cmpl	$0, truncated(%rip)
	je	pt_hint_normal
	lea	hint_more(%rip), %rsi
	jmp	pt_hint_copy
pt_hint_normal:
	lea	hint(%rip), %rsi
pt_hint_copy:
	lea	line(%rip), %rdi
	xor	%ecx, %ecx
pt_copy_hint:
	movzbl	(%rsi,%rcx), %eax
	test	%al, %al
	jz	pt_hint_end
	mov	%al, (%rdi,%rcx)
	inc	%rcx
	jmp	pt_copy_hint
pt_hint_end:
	movb	$0, (%rdi,%rcx)
pt_status_draw:
	mov	%r8, 0x98(%rsp)
	lea	line(%rip), %rsi
	lea	wbuf(%rip), %rdi
	mov	$90, %edx
	call	widen
	mov	%rax, %r15		/* GetClientRect answers 1 on success, and it would eat this */
	/* The window's client, asked for now that a window can grow: a maximised window holds the
	 * whole sentence, a small one holds part of it and ends with an ellipsis. */
	mov	hwnd(%rip), %rcx
	lea	0x70(%rsp), %rdx
	call	*iat+88(%rip)		/* GetClientRect(hwnd, &rc) */
	movl	0x78(%rsp), %ecx	/* the client's width */
	sub	$8, %ecx		/* the text starts 8 px in */
	shr	$3, %ecx		/* the font is 8 px a character */
	lea	wbuf(%rip), %rdi	/* the call above is allowed to clobber rdi, and it does */
	mov	%r15, %rax		/* how many characters the line has */
	call	fit
	mov	%rax, 0x20(%rsp)
	mov	%rbx, %rcx
	mov	$8, %edx
	mov	0x98(%rsp), %r8
	lea	wbuf(%rip), %r9
	call	*iat2+0(%rip)		/* TextOutW */

	mov	hwnd(%rip), %rcx
	lea	0x28(%rsp), %rdx
	call	*iat+80(%rip)		/* EndPaint */
	add	$0xA0, %rsp
	jmp	wp_ret0

/* ---- helpers ---- */

/* load_store(): the whole store into rows, and the distinct paths into paths.
 * setting.list(index, row) answers 0 with the row in place, or NOT_FOUND at the end. */
load_store:
	push	%rbx
	movl	$0, nrows(%rip)
	movl	$0, truncated(%rip)
	xor	%r12, %r12
ls_rows:
	movl	nrows(%rip), %eax
	imul	$232, %rax, %rax
	lea	rows(%rip), %rsi
	add	%rax, %rsi
	mov	%r12, %rdi
	mov	$28, %eax		/* setting.list */
	syscall
	test	%rax, %rax
	jnz	ls_paths
	incl	nrows(%rip)
	inc	%r12
	cmp	$8, %r12
	jb	ls_rows
	/* the table holds ten rows: ask for one more so the window can say there are more */
	mov	$8, %rdi
	lea	rows(%rip), %rsi
	mov	$28, %eax
	syscall
	test	%rax, %rax
	jnz	ls_paths
	movl	$1, truncated(%rip)
ls_paths:
	movl	$0, npaths(%rip)
	xor	%r12, %r12
lp_rows:
	cmpl	nrows(%rip), %r12d
	jae	lp_done
	mov	%r12, %rax
	imul	$232, %rax, %rax
	lea	rows(%rip), %r13
	add	%rax, %r13
	lea	8(%r13), %rsi		/* the key */
	xor	%rcx, %rcx
	xor	%rdx, %rdx
lp_scan:
	movzbl	(%rsi,%rcx), %eax
	test	%al, %al
	jz	lp_have
	cmp	$'\\', %al
	jne	lp_next
	lea	1(%rcx), %rdx
lp_next:
	inc	%rcx
	jmp	lp_scan
lp_have:
	test	%rdx, %rdx
	jz	lp_skip			/* a key with no path in it: nothing to put in the tree */
	dec	%rdx			/* the path's length */
	xor	%r8, %r8
lp_cmp:
	cmpl	npaths(%rip), %r8d
	jae	lp_add
	mov	%r8, %rax
	imul	$176, %rax, %rax
	lea	paths(%rip), %rdi
	add	%rax, %rdi
	xor	%r9, %r9
lp_ceq:
	cmp	%rdx, %r9
	jae	lp_cend
	movzbl	(%rsi,%r9), %eax
	cmp	%al, (%rdi,%r9)
	jne	lp_cnext
	inc	%r9
	jmp	lp_ceq
lp_cend:
	cmpb	$0, (%rdi,%rdx)
	je	lp_skip			/* already in the tree */
lp_cnext:
	inc	%r8
	jmp	lp_cmp
lp_add:
	movl	npaths(%rip), %eax
	cmp	$8, %rax
	jae	lp_skip
	imul	$176, %rax, %rax
	lea	paths(%rip), %rdi
	add	%rax, %rdi
	xor	%r9, %r9
lp_copy:
	cmp	%rdx, %r9
	jae	lp_cz
	movzbl	(%rsi,%r9), %eax
	mov	%al, (%rdi,%r9)
	inc	%r9
	jmp	lp_copy
lp_cz:
	movb	$0, (%rdi,%r9)
	incl	npaths(%rip)
lp_skip:
	inc	%r12
	jmp	lp_rows
lp_done:
	pop	%rbx
	ret

/* row_matches(rdi row, rsi path): eax = 1 when the row's key is under that path */
row_matches:
	lea	8(%rdi), %rcx		/* the row's key, "path\name" */
	xor	%r9, %r9
rm_loop:
	movzbl	(%rsi,%r9), %eax	/* the path byte */
	test	%al, %al
	jz	rm_end			/* the path ran out: check the key's next byte */
	movzbl	(%rcx,%r9), %edx
	cmp	%al, %dl
	jne	rm_no
	inc	%r9
	jmp	rm_loop
rm_end:
	movzbl	(%rcx,%r9), %eax
	test	%al, %al
	jz	rm_yes			/* the key is the path */
	cmp	$'\\', %al
	jne	rm_no			/* a longer name that is not under it */
rm_yes:
	mov	$1, %eax
	ret
rm_no:
	xor	%eax, %eax
	ret

/* build_line(rdi row): "Name = value" into line; rax = the length */
build_line:
	mov	%rdi, %r11
	lea	8(%r11), %rsi
	xor	%rcx, %rcx
	xor	%rdx, %rdx
bl_scan:
	movzbl	(%rsi,%rcx), %eax
	test	%al, %al
	jz	bl_have
	cmp	$'\\', %al
	jne	bl_next
	lea	1(%rcx), %rdx
bl_next:
	inc	%rcx
	jmp	bl_scan
bl_have:
	add	%rsi, %rdx		/* the name, after the last backslash */
	lea	line(%rip), %rdi
	xor	%r9, %r9
bl_name:
	movzbl	(%rdx,%r9), %eax
	test	%al, %al
	jz	bl_sep
	mov	%al, (%rdi,%r9)
	inc	%r9
	jmp	bl_name
bl_sep:
	movb	$' ', (%rdi,%r9)
	inc	%r9
	movb	$'=', (%rdi,%r9)
	inc	%r9
	movb	$' ', (%rdi,%r9)
	inc	%r9
	lea	168(%r11), %rsi		/* the value */
	xor	%rdx, %rdx
bl_val:
	movzbl	(%rsi,%rdx), %eax
	test	%al, %al
	jz	bl_end
	mov	%al, (%rdi,%r9)
	inc	%r9
	inc	%rdx
	jmp	bl_val
bl_end:
	movb	$0, (%rdi,%r9)
	mov	%r9, %rax
	ret

/* widen(rdi destination as UTF-16, rsi source bytes, rdx the most characters): rax = how many */
widen:
	xor	%r9, %r9
wd_loop:
	cmp	%rdx, %r9
	jae	wd_done
	movzbl	(%rsi,%r9), %eax
	test	%al, %al
	jz	wd_done
	mov	%ax, (%rdi,%r9,2)
	inc	%r9
	jmp	wd_loop
wd_done:
	mov	%r9, %rax
	ret

/* fit: cut a widened line to what its column can hold, and say it was cut.
 * in: %rax = characters, %ecx = how many fit, %rdi = the wide buffer
 * out: %rax = characters to draw; the last three are "..." when anything was dropped. */
fit:
	cmp	%rcx, %rax
	jbe	fit_done
	mov	%rcx, %rax
	cmp	$3, %rax
	jb	fit_done
	sub	$3, %rax
	movw	$'.', (%rdi,%rax,2)
	movw	$'.', 2(%rdi,%rax,2)
	movw	$'.', 4(%rdi,%rax,2)
	add	$3, %rax
fit_done:
	ret

/* put_dec(rdi destination, rsi value): the decimal digits, NUL terminated; rax = the length */
put_dec:
	push	%rbp
	mov	%rsp, %rbp
	sub	$0x20, %rsp
	lea	-8(%rbp), %r10		/* digits are written backwards from here */
	mov	%rsi, %rax
	mov	$10, %r9
	xor	%r11, %r11
pd_loop:
	xor	%rdx, %rdx
	div	%r9
	add	$'0', %dl
	dec	%r10
	mov	%dl, (%r10)
	inc	%r11
	test	%rax, %rax
	jnz	pd_loop
	xor	%rcx, %rcx
pd_copy:
	cmp	%r11, %rcx
	jae	pd_done
	movzbl	(%r10,%rcx), %eax
	mov	%al, (%rdi,%rcx)
	inc	%rcx
	jmp	pd_copy
pd_done:
	movb	$0, (%rdi,%rcx)
	mov	%rcx, %rax
	leave
	ret

	.section .data
	.align	8
hwnd:	.quad	0
nrows:	.long	0
npaths:	.long	0
selpath:.long	0
selval:	.long	0
pane:	.long	0
editing:.long	0
editlen:.long	0
statuscode: .long 0
truncated: .long 0
	.align	8
rows:	.space	1856		/* 8 rows of 232 bytes: type, key, value */
paths:	.space	1408		/* 8 paths of 176 bytes */
line:	.space	180
wbuf:	.space	180		/* 90 characters as UTF-16 */
editbuf:.space	40

	.align	2
cls:	.short	69,109,98,101,114,105,120,82,101,103,101,100,105,116,0
title:	.short	82,101,103,105,115,116,114,121,32,69,100,105,116,111,114,0
hint:	.ascii	"click a key, click a value, type a new one, Enter writes it"
	.byte	0
hint_more: .ascii "more values than the window holds: the first eight are shown"
	.byte	0
editing_txt: .ascii "new value: "
	.byte	0
refused_txt: .ascii "the store refused the write, code "
	.byte	0
