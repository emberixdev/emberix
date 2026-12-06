/* SPDX-License-Identifier: Apache-2.0
 *
 * The console shell: the screen belongs to a program, not to the kernel.
 *
 * It takes the console with the Spark call gui.console, giving the kernel the band description it
 * draws above the grid, and then talks to the console the Windows way - WriteConsoleA for text,
 * ReadConsoleInputW for keys, FreeConsole to give the screen back - so the path a real Win32
 * program takes is the path this program takes. Nothing here is special-cased for the shell.
 *
 * Imports (all kernel32):
 *   0 WriteConsoleA  1 ReadConsoleInputW  2 FreeConsole  3 GetStdHandle  4 Sleep  5 ExitProcess
 *
 * Commands, because a shell that answers nothing is a prompt with a story: help, ver, stuck
 * (wedges on purpose: the subject of the Ctrl+Alt+F10 test), exit. Anything else is echoed back
 * with the truth, which is that it is not a command yet.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 48

	.section .data, "aw", @progbits
line_buf:	.space 128
line_len:	.quad 0
cmd_len:	.quad 0
one_char:	.space 1
written:	.long 0
readn:		.long 0
rec:		.space 20

	.text
	.globl _start
_start:
	sub	$0x200, %rsp		/* the ABI's shadow space, then room to work */
	and	$-16, %rsp

	/* gui.console(cols 0, rows 0, band description, its length): the kernel draws the band
	 * above the grid, and this program never touches the band itself. */
	mov	$57, %eax
	xor	%edi, %edi
	xor	%esi, %esi
	lea	band(%rip), %rdx
	mov	$band_len, %r10d
	syscall
	test	%rax, %rax
	jle	no_console

	/* GetStdHandle(STD_OUTPUT_HANDLE): the console's one handle, which is 1 */
	mov	$-11, %ecx
	call	*iat+24(%rip)
	test	%rax, %rax
	jz	no_console
	mov	%rax, %rbx

	lea	boot(%rip), %rcx
	mov	$boot_len, %edx
	call	puts
	call	newline
	lea	prompt(%rip), %rcx
	mov	$prompt_len, %edx
	call	puts

/* ---- the loop: one key event at a time, and a sleep when there is none ---- */
key_loop:
	mov	%rbx, %rcx
	lea	rec(%rip), %rdx
	mov	$1, %r8d
	lea	readn(%rip), %r9
	call	*iat+8(%rip)
	test	%rax, %rax
	jz	done			/* FALSE: the console is not ours any more - the escape took it */
	cmpl	$0, readn(%rip)
	jne	have_key
	mov	$10, %ecx		/* Sleep(10): the desktop keeps drawing while we wait */
	call	*iat+32(%rip)
	jmp	key_loop

have_key:
	movzwl	rec+10(%rip), %ecx	/* wVirtualKeyCode */
	movzwl	rec+14(%rip), %edx	/* UnicodeChar */
	cmp	$0x0D, %ecx		/* Enter */
	je	enter
	cmp	$0x08, %ecx		/* Backspace */
	je	backspace
	cmp	$0x1B, %ecx		/* Escape: forget the line */
	je	escape
	cmpl	$0x20, %edx
	jb	key_loop		/* a key that types nothing */
	mov	line_len(%rip), %rax
	cmp	$120, %rax
	jae	key_loop		/* the line is full: the character is dropped, not wrapped */
	/* line_buf(%rax) assembles as an absolute 32-bit address (0x2000), and a PE with no
	 * .reloc section is not moved by any loader: the store would land on address 0x2000 and
	 * fault the moment a key is typed. Take the address from rip and index off that. */
	lea	line_buf(%rip), %rcx
	mov	%dl, (%rcx,%rax)
	inc	%rax
	mov	%rax, line_len(%rip)
	mov	%dl, one_char(%rip)
	lea	one_char(%rip), %rcx
	mov	$1, %edx
	call	puts
	jmp	key_loop

backspace:
	mov	line_len(%rip), %rax
	test	%rax, %rax
	jz	key_loop
	dec	%rax
	mov	%rax, line_len(%rip)
	lea	erase(%rip), %rcx	/* backspace, space, backspace */
	mov	$3, %edx
	call	puts
	jmp	key_loop

escape:
	movq	$0, line_len(%rip)
	call	newline
	lea	prompt(%rip), %rcx
	mov	$prompt_len, %edx
	call	puts
	jmp	key_loop

enter:
	mov	line_len(%rip), %rax
	mov	%rax, cmd_len(%rip)
	movq	$0, line_len(%rip)
	call	newline
	call	run_line
	lea	prompt(%rip), %rcx
	mov	$prompt_len, %edx
	call	puts
	jmp	key_loop

/* ---- the commands ---- */
run_line:
	mov	cmd_len(%rip), %rdx
	test	%rdx, %rdx
	jz	rl_done
	cmp	$4, %rdx
	jne	rl_try3
	cmpl	$0x706C6568, line_buf(%rip)	/* "help" */
	je	cmd_help
	cmpl	$0x74697865, line_buf(%rip)	/* "exit" */
	je	cmd_exit
	jmp	rl_echo
rl_try3:
	cmp	$3, %rdx
	jne	rl_try5
	cmpl	$0x00726576, line_buf(%rip)	/* "ver" */
	je	cmd_ver
	jmp	rl_echo
rl_try5:
	cmp	$5, %rdx
	jne	rl_echo
	cmpl	$0x63757473, line_buf(%rip)	/* "stuc" */
	jne	rl_echo
	cmpb	$0x6B, line_buf+4(%rip)		/* 'k' */
	jne	rl_echo
	/* The deliberate wedge: the console stays ours and this loop never reads another key.
	 * Ctrl+Alt+F10 is the kernel's answer, and it does not ask this program's permission. */
	lea	stuck_text(%rip), %rcx
	mov	$stuck_len, %edx
	call	puts
wedge:
	jmp	wedge

cmd_help:
	lea	help_text(%rip), %rcx
	mov	$help_len, %edx
	call	puts
	jmp	rl_done

cmd_ver:
	lea	ver_text(%rip), %rcx
	mov	$ver_len, %edx
	call	puts
	jmp	rl_done

cmd_exit:
	call	*iat+16(%rip)			/* FreeConsole: the whole screen goes back */
	xor	%ecx, %ecx
	call	*iat+40(%rip)			/* ExitProcess(0) */

rl_echo:
	/* anything else is echoed back, with the one thing this shell can honestly say about it */
	lea	not_yet(%rip), %rcx
	mov	$not_yet_len, %edx
	call	puts
	lea	line_buf(%rip), %rcx
	mov	cmd_len(%rip), %rdx
	call	puts
	call	newline
rl_done:
	ret

/* ---- small helpers: write a string, write a newline ---- */
/* puts(text in rcx, chars in rdx) */
puts:
	push	%rbp
	mov	%rsp, %rbp
	and	$-16, %rsp		/* every caller gets the same alignment, whatever it did */
	sub	$0x40, %rsp
	mov	%rcx, %r10
	mov	%rdx, %r11
	mov	%rbx, %rcx
	mov	%r10, %rdx
	mov	%r11, %r8
	lea	written(%rip), %r9
	movq	$0, 0x20(%rsp)
	call	*iat+0(%rip)
	leave
	ret

newline:
	push	%rbp
	mov	%rsp, %rbp
	lea	crlf(%rip), %rcx
	mov	$2, %edx
	call	puts
	leave
	ret

no_console:
	lea	failed(%rip), %rcx
	mov	$failed_len, %edx
	call	puts
	mov	$1, %ecx
	call	*iat+40(%rip)			/* ExitProcess(1) */
done:
	xor	%ecx, %ecx
	call	*iat+40(%rip)			/* ExitProcess(0) */

/* ---- the text ---- */
band:
	.ascii	"title=Emberix command console\n"
	.ascii	"summary=A text shell in a Cup: the band is the system's, the grid is the program's.\n"
	.ascii	"rule=1\n"
band_len = . - band

boot:
	.ascii	"Emberix " EMBERIX_VER_STR " console shell. The screen belongs to a program.\r\n"
	.ascii	"Type help, ver, stuck or exit.\r\n"
boot_len = . - boot

prompt:		.ascii "A:\\> "
prompt_len = . - prompt

crlf:		.ascii "\r\n"
erase:		.ascii "\b \b"

help_text:
	.ascii	"help  this list\r\n"
	.ascii	"ver   the version\r\n"
	.ascii	"stuck wedge on purpose, for the Ctrl+Alt+F10 test\r\n"
	.ascii	"exit  give the screen back\r\n"
help_len = . - help_text

ver_text:
	.ascii	"Emberix " EMBERIX_VER_STR " console shell, NT 5.2 personality, x86-64\r\n"
ver_len = . - ver_text

stuck_text:
	.ascii	"this program will not read another key. Ctrl+Alt+F10 takes the screen back.\r\n"
stuck_len = . - stuck_text

not_yet:
	.ascii	"not a command yet: "
not_yet_len = . - not_yet

failed:
	.ascii	"no console: another program owns the screen.\r\n"
failed_len = . - failed
