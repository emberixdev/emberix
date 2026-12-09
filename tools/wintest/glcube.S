/* SPDX-License-Identifier: Apache-2.0
 *
 * GlCube: a Win32 program that draws a turning cube through opengl32.dll. Hand-written assembly
 * for the same reason the other test programs are: there is no compiler here that targets the
 * image, and a program written by hand proves the import table, the calling convention and the
 * library together, which a C file compiled on the host would not.
 *
 *   WinMain: RegisterClassExW, CreateWindowExW, ChoosePixelFormat, SetPixelFormat,
 *            wglCreateContext, wglMakeCurrent, then it reads
 *            glGetString(GL_VERSION) and checks the first character (a ring-3 program can only
 *            do that if the string was placed in its own memory), checks glGetError is 0, shows
 *            the window and runs the message loop.
 *   WndProc: WM_PAINT clears, sets up a perspective projection, turns the cube a little, draws six
 *            quads with a colour each, and swaps the buffers. Every other message goes to
 *            DefWindowProcW.
 *
 * Imports, in the order tools/mkpexe2.py is given them (the IAT addresses below are
 * iat + 8 * index):
 *   opengl32 0 glClear        1 glClearColor   2 glViewport     3 glMatrixMode
 *            4 glLoadIdentity 5 glFrustum      6 glTranslatef   7 glRotatef
 *            8 glBegin        9 glEnd         10 glVertex3f    11 glColor3f
 *           12 glEnable      13 glDisable     14 glShadeModel  15 glGetError
 *           16 glGetString   17 wglCreateContext 18 wglMakeCurrent 19 wglSwapBuffers
 *   user32   0 RegisterClassExW 1 CreateWindowExW 2 ShowWindow  3 UpdateWindow
 *            4 GetMessageW    5 TranslateMessage 6 DispatchMessageW 7 DefWindowProcW
 *            8 BeginPaint     9 EndPaint      10 GetClientRect
 *   kernel32 0 ExitProcess
 *   gdi32    0 ChoosePixelFormat 1 SetPixelFormat
 *
 * Exit codes: 0 the loop ended, 7 the GL wiring failed (pixel format, context, version string or
 * glGetError).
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
	.section .iat4, "aw", @progbits
	.globl iat4
iat4:	.space 192

	.text
	.globl _start
_start:
	sub	$0x2B8, %rsp		/* 0x20 shadow space, then the frame */
	lea	0x20(%rsp), %rbx

	/* WNDCLASSEXW, 80 bytes, at rbx */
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
	movl	$80, 0x00(%rbx)		/* cbSize */
	lea	wndproc(%rip), %rax
	mov	%rax, 0x08(%rbx)	/* lpfnWndProc */
	lea	cls(%rip), %rax
	mov	%rax, 0x40(%rbx)	/* lpszClassName */
	mov	%rbx, %rcx
	call	*iat2+0(%rip)		/* RegisterClassExW */

	xor	%ecx, %ecx
	lea	cls(%rip), %rdx
	lea	title(%rip), %r8
	mov	$0x00CF0000, %r9d	/* WS_OVERLAPPEDWINDOW */
	movl	$40, 0x00(%rbx)		/* x */
	movl	$40, 0x08(%rbx)		/* y */
	movl	$360, 0x10(%rbx)	/* w */
	movl	$320, 0x18(%rbx)	/* h */
	xor	%eax, %eax
	mov	%rax, 0x20(%rbx)	/* parent */
	mov	%rax, 0x28(%rbx)	/* menu */
	mov	%rax, 0x30(%rbx)	/* instance */
	mov	%rax, 0x38(%rbx)	/* param */
	call	*iat2+8(%rip)		/* CreateWindowExW */
	mov	%rax, hwnd(%rip)
	test	%rax, %rax
	jz	fail

	/* the pixel-format path a Windows GL program walks before it can have a context: fill a
	 * PIXELFORMATDESCRIPTOR, ask for a format, set it on the window */
	lea	0x50(%rbx), %rdi
	xor	%eax, %eax
	mov	%rax, 0x00(%rdi)
	mov	%rax, 0x08(%rdi)
	mov	%rax, 0x10(%rdi)
	mov	%rax, 0x18(%rdi)
	mov	%rax, 0x20(%rdi)
	movw	$40, 0x00(%rdi)		/* nSize */
	movw	$1, 0x02(%rdi)		/* nVersion */
	movl	$0x25, 0x04(%rdi)	/* DRAW_TO_WINDOW | SUPPORT_OPENGL | DOUBLEBUFFER */
	movb	$32, 0x09(%rdi)		/* cColorBits */
	movb	$24, 0x17(%rdi)		/* cDepthBits */
	mov	hwnd(%rip), %rcx
	mov	%rdi, %rdx
	call	*iat4+0(%rip)		/* ChoosePixelFormat */
	test	%eax, %eax
	jz	fail
	mov	%eax, %edx
	mov	hwnd(%rip), %rcx
	lea	0x50(%rbx), %r8
	call	*iat4+8(%rip)		/* SetPixelFormat */
	test	%eax, %eax
	jz	fail

	/* the GL context, bound to that window */
	xor	%ecx, %ecx
	call	*iat+136(%rip)		/* wglCreateContext */
	mov	%rax, hglrc(%rip)
	test	%rax, %rax
	jz	fail
	mov	hwnd(%rip), %rcx
	mov	%rax, %rdx
	call	*iat+144(%rip)		/* wglMakeCurrent */
	test	%eax, %eax
	jz	fail

	/* glGetString returns a pointer this program dereferences: if it were kernel memory the
	 * read below would fault, which is exactly what this check is for */
	mov	$0x1F02, %ecx		/* GL_VERSION */
	call	*iat+128(%rip)
	test	%rax, %rax
	jz	fail
	cmpb	$0x31, (%rax)		/* '1' */
	jne	fail
	call	*iat+120(%rip)		/* glGetError */
	test	%eax, %eax
	jnz	fail

	mov	hwnd(%rip), %rcx
	mov	$1, %edx
	call	*iat2+16(%rip)		/* ShowWindow */
	mov	hwnd(%rip), %rcx
	call	*iat2+24(%rip)		/* UpdateWindow */

loop:
	lea	0x120(%rsp), %rcx
	xor	%edx, %edx
	xor	%r8d, %r8d
	xor	%r9d, %r9d
	call	*iat2+32(%rip)		/* GetMessageW */
	test	%eax, %eax
	jle	done
	lea	0x120(%rsp), %rcx
	call	*iat2+40(%rip)		/* TranslateMessage */
	lea	0x120(%rsp), %rcx
	call	*iat2+48(%rip)		/* DispatchMessageW */
	jmp	loop
done:
	xor	%ecx, %ecx
	call	*iat3+0(%rip)		/* ExitProcess(0) */

fail:
	mov	$7, %ecx
	call	*iat3+0(%rip)		/* ExitProcess(7) */

/* ---- the window procedure ------------------------------------------------------------------- */
wndproc:
	sub	$0x28, %rsp
	cmp	$0x000F, %edx		/* WM_PAINT */
	je	1f
	call	*iat2+56(%rip)		/* DefWindowProcW */
	add	$0x28, %rsp
	ret
1:	add	$0x28, %rsp
	jmp	paint			/* paint has its own frame and returns to our caller */

/* The frame: 0x20 the stack arguments of glFrustum, 0x40 the PAINTSTRUCT (72 bytes),
 * 0x90 the client rectangle (16 bytes). */
paint:
	push	%rbx
	push	%r12
	push	%r13
	push	%r14
	sub	$0xB8, %rsp
	mov	%rcx, %rbx		/* hwnd */
	mov	%rbx, %rcx
	lea	0x40(%rsp), %rdx
	call	*iat2+64(%rip)		/* BeginPaint */

	movss	f012(%rip), %xmm0
	movss	f012(%rip), %xmm1
	movss	f018(%rip), %xmm2
	movss	f1(%rip), %xmm3
	call	*iat+8(%rip)		/* glClearColor */
	mov	$0x4100, %ecx		/* colour and depth */
	call	*iat+0(%rip)		/* glClear */

	mov	%rbx, %rcx
	lea	0x90(%rsp), %rdx
	call	*iat2+80(%rip)		/* GetClientRect */
	mov	$360, %r8d		/* the size the window was created at */
	mov	$320, %r9d
	test	%eax, %eax
	jz	2f			/* no rect: draw into the size we asked for */
	mov	0x98(%rsp), %r8d	/* right */
	mov	0x9C(%rsp), %r9d	/* bottom */
2:	xor	%ecx, %ecx
	xor	%edx, %edx
	call	*iat+16(%rip)		/* glViewport */

	mov	$0x1701, %ecx
	call	*iat+24(%rip)		/* glMatrixMode(GL_PROJECTION) */
	call	*iat+32(%rip)		/* glLoadIdentity */
	movss	fm1(%rip), %xmm0
	movss	f1(%rip), %xmm1
	movss	fm1(%rip), %xmm2
	movss	f1(%rip), %xmm3
	movss	f15(%rip), %xmm4
	movss	%xmm4, 0x20(%rsp)	/* the fifth argument, on the stack */
	movss	f10(%rip), %xmm5
	movss	%xmm5, 0x28(%rsp)	/* the sixth */
	call	*iat+40(%rip)		/* glFrustum(-1,1,-1,1,1.5,10) */

	mov	$0x1700, %ecx
	call	*iat+24(%rip)		/* glMatrixMode(GL_MODELVIEW) */
	call	*iat+32(%rip)		/* glLoadIdentity */
	xorps	%xmm0, %xmm0
	xorps	%xmm1, %xmm1
	movss	fm45(%rip), %xmm2
	call	*iat+48(%rip)		/* glTranslatef(0,0,-4.5) */
	movss	angle(%rip), %xmm0
	xorps	%xmm1, %xmm1
	movss	f1(%rip), %xmm2
	xorps	%xmm3, %xmm3
	call	*iat+56(%rip)		/* glRotatef(angle,0,1,0) */

	mov	$0x0B71, %ecx
	call	*iat+96(%rip)		/* glEnable(GL_DEPTH_TEST) */
	mov	$0x1D01, %ecx
	call	*iat+112(%rip)		/* glShadeModel(GL_SMOOTH) */

	lea	faces(%rip), %r12
	mov	$6, %r13d
face:
	movss	0(%r12), %xmm0
	movss	4(%r12), %xmm1
	movss	8(%r12), %xmm2
	call	*iat+88(%rip)		/* glColor3f */
	mov	$7, %ecx
	call	*iat+64(%rip)		/* glBegin(GL_QUADS) */
	add	$12, %r12
	mov	$4, %r14d
vert:
	movss	0(%r12), %xmm0
	movss	4(%r12), %xmm1
	movss	8(%r12), %xmm2
	call	*iat+80(%rip)		/* glVertex3f */
	add	$12, %r12
	dec	%r14d
	jnz	vert
	call	*iat+72(%rip)		/* glEnd */
	dec	%r13d
	jnz	face

	movss	angle(%rip), %xmm0
	addss	step(%rip), %xmm0
	movss	%xmm0, angle(%rip)	/* the next frame turns a little */

	mov	%rbx, %rcx
	lea	0x40(%rsp), %rdx
	call	*iat2+72(%rip)		/* EndPaint */
	mov	%rbx, %rcx
	call	*iat+152(%rip)		/* wglSwapBuffers */

	add	$0xB8, %rsp
	pop	%r14
	pop	%r13
	pop	%r12
	pop	%rbx
	xor	%eax, %eax
	ret

/* ---- the data the program draws from -------------------------------------------------------- */
	.align	8
hwnd:	.quad	0
hglrc:	.quad	0
	.align	4
angle:	.float	0.0
step:	.float	15.0
f1:	.float	1.0
fm1:	.float	-1.0
f012:	.float	0.12
f018:	.float	0.18
f15:	.float	1.5
f10:	.float	10.0
fm45:	.float	-4.5

/* Six faces: a colour, then four corners anticlockwise seen from outside. */
	.align	4
faces:
	.float	1.00, 0.20, 0.20		/* front, +z */
	.float	-1.0, -1.0,  1.0
	.float	 1.0, -1.0,  1.0
	.float	 1.0,  1.0,  1.0
	.float	-1.0,  1.0,  1.0
	.float	0.20, 0.90, 0.30		/* back, -z */
	.float	 1.0, -1.0, -1.0
	.float	-1.0, -1.0, -1.0
	.float	-1.0,  1.0, -1.0
	.float	 1.0,  1.0, -1.0
	.float	0.20, 0.40, 1.00		/* left, -x */
	.float	-1.0, -1.0, -1.0
	.float	-1.0, -1.0,  1.0
	.float	-1.0,  1.0,  1.0
	.float	-1.0,  1.0, -1.0
	.float	1.00, 0.85, 0.20		/* right, +x */
	.float	 1.0, -1.0,  1.0
	.float	 1.0, -1.0, -1.0
	.float	 1.0,  1.0, -1.0
	.float	 1.0,  1.0,  1.0
	.float	0.80, 0.30, 0.90		/* top, +y */
	.float	-1.0,  1.0,  1.0
	.float	 1.0,  1.0,  1.0
	.float	 1.0,  1.0, -1.0
	.float	-1.0,  1.0, -1.0
	.float	0.20, 0.90, 0.90		/* bottom, -y */
	.float	-1.0, -1.0, -1.0
	.float	 1.0, -1.0, -1.0
	.float	 1.0, -1.0,  1.0
	.float	-1.0, -1.0,  1.0

	.align	2
cls:	.short	71, 108, 67, 117, 98, 101, 0			/* "GlCube" */
title:	.short	69, 109, 98, 101, 114, 105, 120, 32, 79, 112, 101, 110, 71, 76, 0
								/* "Emberix OpenGL" */
