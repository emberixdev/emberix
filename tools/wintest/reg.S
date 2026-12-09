/* SPDX-License-Identifier: Apache-2.0
 *
 * reg.exe: the settings store, from a program instead of from the shell.
 *
 * The shell hands this program the raw rest of the line it was typed on - not three words it
 * had already split - and the program parses it itself, on the argument model reg.exe uses:
 * a verb, a key, and switches with a value after each one.
 *
 *   reg list [<path>]
 *   reg get    <path> /v <name>
 *   reg set    <path> /v <name> /d <data> [/t REG_DWORD|REG_SZ]
 *   reg delete <path> /v <name>
 *
 * That is why the line has to arrive whole: `set Software\Emberix\Taskbar /v Thickness /d 44`
 * is six words, and a shell that stopped at three would have thrown away the value. A quoted
 * value keeps its spaces: /d "a dark bar".
 *
 * The store is reached with the Spark calls setting.get (26), setting.set (27) and
 * setting.list (28); a set with no value removes the name, which is what delete is.
 *
 * It owns the screen while it runs - the console, not a window - because a command's output is
 * text and the console is where text goes. It gives the screen back when a key is pressed, and
 * the Cup ending would give it back even if this program never did.
 *
 * Imports, in the order tools/mkpexe2.py is given them (iat + 8 * index):
 *   0 WriteConsoleA  1 ReadConsoleInputW  2 FreeConsole  3 GetStdHandle
 *   4 GetCommandLineA  5 Sleep  6 ExitProcess
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 56

	.section .data, "aw", @progbits
line:	.space	176
key:	.space	176
val:	.space	96
lbuf:	.space	240
onech:	.space	1
written:.long	0
readn:	.long	0
rec:	.space	20
verbp:	.quad	0
verbl:	.quad	0
keyp:	.quad	0
keyl:	.quad	0
swv:	.quad	0
swvl:	.quad	0
swd:	.quad	0
swdl:	.quad	0
swt:	.quad	0
swtl:	.quad	0

	.text
	.globl _start
_start:
	sub	$0x200, %rsp
	and	$-16, %rsp

	/* gui.console(cols 0, rows 0, band, its length): the screen is this program's */
	mov	$57, %eax
	xor	%edi, %edi
	xor	%esi, %esi
	lea	band(%rip), %rdx
	mov	$band_len, %r10d
	syscall
	test	%rax, %rax
	jle	no_console

	mov	$-11, %ecx
	call	*iat+24(%rip)			/* GetStdHandle(STD_OUTPUT_HANDLE) */
	test	%rax, %rax
	jz	no_console
	mov	%rax, %rbx

	call	*iat+32(%rip)			/* GetCommandLineA */
	mov	%rax, %rdx
	lea	line(%rip), %rdi
	mov	$170, %esi
	call	copy_z

	/* the line as it arrived, printed back before anything is done with it */
	lea	pre(%rip), %rcx
	mov	$pre_len, %edx
	call	puts
	lea	line(%rip), %rcx
	call	puts_z
	call	newline

	/* ---- the parse: the program's own name, then verb, key, then switches ----
	 * GetCommandLineA gives the whole line, program name first, exactly as it does on Windows:
	 * "/Apps/reg.exe set ...". The first word is this program and is not a verb. */
	lea	line(%rip), %r13
	call	next_tok
	test	%rax, %rax
	jz	usage
	call	next_tok			/* the verb */
	test	%rax, %rax
	jz	usage
	mov	%rax, verbp(%rip)
	mov	%rdx, verbl(%rip)

	call	next_tok
	mov	%rax, keyp(%rip)
	mov	%rdx, keyl(%rip)

sw_loop:
	call	next_tok
	test	%rax, %rax
	jz	dispatch
	cmpb	$'/', (%rax)
	jne	sw_loop				/* a bare word this program does not use */
	cmp	$2, %rdx
	jne	sw_loop
	movzbl	1(%rax), %ecx
	push	%rcx
	call	next_tok			/* the switch's own value */
	pop	%rcx
	cmp	$'v', %cl
	je	sw_got_v
	cmp	$'d', %cl
	je	sw_got_d
	cmp	$'t', %cl
	je	sw_got_t
	jmp	sw_loop
sw_got_v:
	mov	%rax, swv(%rip)
	mov	%rdx, swvl(%rip)
	jmp	sw_loop
sw_got_d:
	mov	%rax, swd(%rip)
	mov	%rdx, swdl(%rip)
	jmp	sw_loop
sw_got_t:
	mov	%rax, swt(%rip)
	mov	%rdx, swtl(%rip)
	jmp	sw_loop

dispatch:
	mov	verbp(%rip), %rcx
	mov	verbl(%rip), %rdx
	lea	l_list(%rip), %rsi
	mov	$4, %r8d
	call	eq
	test	%eax, %eax
	jnz	do_list
	mov	verbp(%rip), %rcx
	mov	verbl(%rip), %rdx
	lea	l_get(%rip), %rsi
	mov	$3, %r8d
	call	eq
	test	%eax, %eax
	jnz	do_get
	mov	verbp(%rip), %rcx
	mov	verbl(%rip), %rdx
	lea	l_set(%rip), %rsi
	mov	$3, %r8d
	call	eq
	test	%eax, %eax
	jnz	do_set
	mov	verbp(%rip), %rcx
	mov	verbl(%rip), %rdx
	lea	l_del(%rip), %rsi
	mov	$6, %r8d
	call	eq
	test	%eax, %eax
	jnz	do_delete
	jmp	usage

/* ---- reg list [<path>] ---- */
do_list:
	xor	%r12, %r12			/* the store's index */
list_loop:
	mov	%r12, %rdi
	lea	lbuf(%rip), %rsi
	mov	$28, %eax			/* setting.list */
	syscall
	test	%rax, %rax
	jz	list_row			/* 0 is OK: the row is in lbuf */
	cmp	$5, %rax			/* NOT_FOUND: that is the end of the store */
	je	list_end
	jmp	refused_code
list_row:
	/* a path given filters the listing: only rows whose key starts with it */
	cmpq	$0, keyl(%rip)
	je	list_show
	lea	lbuf+8(%rip), %rcx
	mov	keyp(%rip), %rsi
	mov	keyl(%rip), %rdx
	call	prefix
	test	%eax, %eax
	jz	list_next
list_show:
	lea	lbuf+8(%rip), %rcx
	call	puts_z
	lea	sep(%rip), %rcx
	mov	$sep_len, %edx
	call	puts
	movq	lbuf(%rip), %rax
	cmp	$2, %rax
	je	list_quote
	lea	lbuf+168(%rip), %rcx
	call	puts_z
	call	newline
	jmp	list_next
list_quote:
	lea	quo(%rip), %rcx
	mov	$1, %edx
	call	puts
	lea	lbuf+168(%rip), %rcx
	call	puts_z
	lea	quo(%rip), %rcx
	mov	$1, %edx
	call	puts
	call	newline
list_next:
	inc	%r12
	jmp	list_loop
list_end:
	test	%r12, %r12
	jnz	finish
	lea	empty(%rip), %rcx
	mov	$empty_len, %edx
	call	puts
	call	newline
	jmp	finish

/* ---- reg get <path> /v <name> ---- */
do_get:
	call	build_key
	test	%eax, %eax
	jz	usage
	lea	key(%rip), %rdi
	lea	lbuf(%rip), %rsi
	mov	$26, %eax			/* setting.get */
	syscall
	test	%rax, %rax
	jz	got_it				/* 0 is OK; the type is in lbuf */
	cmp	$5, %rax			/* NOT_FOUND has its own words */
	je	not_found
	jmp	refused_code
got_it:
	lea	key(%rip), %rcx
	call	puts_z
	lea	sep(%rip), %rcx
	mov	$sep_len, %edx
	call	puts
	movq	lbuf(%rip), %rax
	cmp	$2, %rax
	je	get_quote
	lea	lbuf+168(%rip), %rcx
	call	puts_z
	call	newline
	jmp	finish
get_quote:
	lea	quo(%rip), %rcx
	mov	$1, %edx
	call	puts
	lea	lbuf+168(%rip), %rcx
	call	puts_z
	lea	quo(%rip), %rcx
	mov	$1, %edx
	call	puts
	call	newline
	jmp	finish
not_found:
	lea	key(%rip), %rcx
	call	puts_z
	lea	nokey(%rip), %rcx
	mov	$nokey_len, %edx
	call	puts
	call	newline
	jmp	finish

/* ---- reg set <path> /v <name> /d <data> [/t TYPE] ---- */
do_set:
	call	build_key
	test	%eax, %eax
	jz	usage
	/* the data, in a buffer of its own, NUL terminated */
	lea	val(%rip), %rdi
	mov	swd(%rip), %rsi
	mov	swdl(%rip), %rdx
	call	copy_n
	lea	val(%rip), %rdi
	movb	$0, (%rdi,%rdx)

	/* the type: /t says so, and without it digits are a number and anything else is words */
	mov	$0, %r12d
	cmpq	$0, swtl(%rip)
	je	auto_type
	mov	swt(%rip), %rcx
	mov	swtl(%rip), %rdx
	lea	t_sz(%rip), %rsi
	mov	$6, %r8d
	call	eq
	test	%eax, %eax
	jnz	type_string
	mov	swt(%rip), %rcx
	mov	swtl(%rip), %rdx
	lea	t_dw(%rip), %rsi
	mov	$9, %r8d
	call	eq
	test	%eax, %eax
	jnz	type_dword
	lea	badtype(%rip), %rcx
	mov	$badtype_len, %edx
	call	puts
	call	newline
	jmp	finish
auto_type:
	cmpq	$0, swdl(%rip)
	je	type_string
	mov	swd(%rip), %rcx
	mov	swdl(%rip), %rdx
	call	digits
	test	%eax, %eax
	jz	type_string
type_dword:
	mov	$1, %r12d
	jmp	set_call
type_string:
	mov	$2, %r12d
set_call:
	lea	key(%rip), %rdi
	lea	val(%rip), %rsi
	mov	%r12, %rdx
	mov	$27, %eax			/* setting.set */
	syscall
	test	%rax, %rax
	jnz	refused_code
	lea	wrote(%rip), %rcx
	mov	$wrote_len, %edx
	call	puts
	lea	key(%rip), %rcx
	call	puts_z
	lea	sep(%rip), %rcx
	mov	$sep_len, %edx
	call	puts
	cmp	$2, %r12
	je	set_quote
	lea	val(%rip), %rcx
	call	puts_z
	call	newline
	jmp	finish
set_quote:
	lea	quo(%rip), %rcx
	mov	$1, %edx
	call	puts
	lea	val(%rip), %rcx
	call	puts_z
	lea	quo(%rip), %rcx
	mov	$1, %edx
	call	puts
	call	newline
	jmp	finish
/* A refusal from the store names the key and says which refusal it was. The code is the
 * Spark error the call returned, so the words and the number cannot drift apart. */
refused_code:
	mov	%rax, %r14			/* the code */
	lea	key(%rip), %rcx
	call	puts_z
	cmp	$1, %r14
	je	rc_invalid
	cmp	$2, %r14
	je	rc_prohibited
	cmp	$10, %r14
	je	rc_large
	cmp	$11, %r14
	je	rc_space
	lea	rc_other(%rip), %rcx
	mov	$rc_other_len, %edx
	call	puts
	mov	%r14, %rcx
	call	put_uint
	call	newline
	jmp	finish
rc_invalid:
	lea	rc_bad(%rip), %rcx
	mov	$rc_bad_len, %edx
	call	puts
	call	newline
	jmp	finish
rc_prohibited:
	lea	rc_denied(%rip), %rcx
	mov	$rc_denied_len, %edx
	call	puts
	call	newline
	jmp	finish
rc_large:
	lea	rc_big(%rip), %rcx
	mov	$rc_big_len, %edx
	call	puts
	call	newline
	jmp	finish
rc_space:
	lea	rc_full(%rip), %rcx
	mov	$rc_full_len, %edx
	call	puts
	call	newline
	jmp	finish

/* ---- reg delete <path> /v <name> ---- */
do_delete:
	call	build_key
	test	%eax, %eax
	jz	usage
	lea	key(%rip), %rdi
	xor	%esi, %esi			/* no value: the name goes */
	xor	%edx, %edx
	mov	$27, %eax			/* setting.set */
	syscall
	test	%rax, %rax
	jz	del_done
	cmp	$5, %rax			/* NOT_FOUND: nothing was there to remove */
	je	del_failed
	jmp	refused_code
del_done:
	lea	removed(%rip), %rcx
	mov	$removed_len, %edx
	call	puts
	lea	key(%rip), %rcx
	call	puts_z
	call	newline
	jmp	finish
del_failed:
	lea	key(%rip), %rcx
	call	puts_z
	lea	noent(%rip), %rcx
	mov	$noent_len, %edx
	call	puts
	call	newline
	jmp	finish

usage:
	lea	use(%rip), %rcx
	mov	$use_len, %edx
	call	puts

/* ---- hold the screen until a key, then give it back ---- */
finish:
	lea	anykey(%rip), %rcx
	mov	$anykey_len, %edx
	call	puts
key_loop:
	mov	%rbx, %rcx
	lea	rec(%rip), %rdx
	mov	$1, %r8d
	lea	readn(%rip), %r9
	call	*iat+8(%rip)			/* ReadConsoleInputW */
	test	%rax, %rax
	jz	done
	cmpl	$0, readn(%rip)
	jne	done
	mov	$10, %ecx
	call	*iat+40(%rip)			/* Sleep(10) */
	jmp	key_loop
done:
	call	*iat+16(%rip)			/* FreeConsole */
	xor	%ecx, %ecx
	call	*iat+48(%rip)			/* ExitProcess(0) */

no_console:
	lea	failed(%rip), %rcx
	mov	$failed_len, %edx
	call	puts
	mov	$1, %ecx
	call	*iat+48(%rip)			/* ExitProcess(1) */

/* ---- helpers ---- */

/* build_key(): "path\name" into key, from the key word and /v. eax = 1 when both are there. */
build_key:
	push	%rbp
	mov	%rsp, %rbp
	lea	key(%rip), %rdi
	mov	keyp(%rip), %rsi
	mov	keyl(%rip), %rdx
	call	copy_n
	mov	%rdx, %r12			/* the path's length */
	test	%r12, %r12
	jz	bk_no
	cmpq	$0, swvl(%rip)
	je	bk_no
	lea	key(%rip), %rdi
	movb	$'\\', (%rdi,%r12)
	inc	%r12
	lea	key(%rip), %rdi
	add	%r12, %rdi
	mov	swv(%rip), %rsi
	mov	swvl(%rip), %rdx
	call	copy_n
	lea	key(%rip), %rdi
	add	%r12, %rdi
	movb	$0, (%rdi,%rdx)
	mov	$1, %eax
	leave
	ret
bk_no:
	xor	%eax, %eax
	leave
	ret

/* next_tok(): the next word from r13, in rax (pointer) and rdx (length); rax = 0 at the end.
 * A word in double quotes is one word, spaces and all, and the quotes are not part of it. */
next_tok:
nt_skip:
	movzbl	(%r13), %ecx
	cmp	$' ', %cl
	jne	nt_start
	inc	%r13
	jmp	nt_skip
nt_start:
	test	%cl, %cl
	jz	nt_end
	cmp	$'"', %cl
	jne	nt_plain
	inc	%r13
	mov	%r13, %rax
nt_qscan:
	movzbl	(%r13), %ecx
	test	%cl, %cl
	jz	nt_qdone
	cmp	$'"', %cl
	je	nt_qdone
	inc	%r13
	jmp	nt_qscan
nt_qdone:
	mov	%r13, %rdx
	sub	%rax, %rdx
	cmpb	$'"', (%r13)
	jne	nt_ret
	inc	%r13
nt_ret:
	ret
nt_plain:
	mov	%r13, %rax
nt_scan:
	movzbl	(%r13), %ecx
	test	%cl, %cl
	jz	nt_done
	cmp	$' ', %cl
	je	nt_done
	inc	%r13
	jmp	nt_scan
nt_done:
	mov	%r13, %rdx
	sub	%rax, %rdx
	ret
nt_end:
	xor	%eax, %eax
	xor	%edx, %edx
	ret

/* eq(rcx pointer, rdx length, rsi text, r8 its length): eax = 1 when they are the same word */
eq:
	cmp	%r8, %rdx
	jne	eq_no
	xor	%r9, %r9
eq_loop:
	cmp	%r8, %r9
	jae	eq_yes
	movzbl	(%rcx,%r9), %eax
	cmp	%al, (%rsi,%r9)
	jne	eq_no
	inc	%r9
	jmp	eq_loop
eq_yes:
	mov	$1, %eax
	ret
eq_no:
	xor	%eax, %eax
	ret

/* prefix(rcx string, rsi prefix, rdx its length): eax = 1 when the string starts with it */
prefix:
	xor	%r9, %r9
pf_loop:
	cmp	%rdx, %r9
	jae	pf_yes
	movzbl	(%rcx,%r9), %eax
	cmp	%al, (%rsi,%r9)
	jne	pf_no
	inc	%r9
	jmp	pf_loop
pf_yes:
	mov	$1, %eax
	ret
pf_no:
	xor	%eax, %eax
	ret

/* digits(rcx pointer, rdx length): eax = 1 when every byte is a decimal digit */
digits:
	test	%rdx, %rdx
	jz	dg_no
	xor	%r9, %r9
dg_loop:
	cmp	%rdx, %r9
	jae	dg_yes
	movzbl	(%rcx,%r9), %eax
	cmp	$'0', %al
	jb	dg_no
	cmp	$'9', %al
	ja	dg_no
	inc	%r9
	jmp	dg_loop
dg_yes:
	mov	$1, %eax
	ret
dg_no:
	xor	%eax, %eax
	ret

/* copy_n(rdi to, rsi from, rdx count): rdx comes back as the count it copied */
copy_n:
	xor	%r9, %r9
cn_loop:
	cmp	%rdx, %r9
	jae	cn_done
	test	%rsi, %rsi
	jz	cn_done
	movzbl	(%rsi,%r9), %eax
	mov	%al, (%rdi,%r9)
	inc	%r9
	jmp	cn_loop
cn_done:
	mov	%r9, %rdx
	ret

/* copy_z(rdi to, rsi cap, rdx from): copy a NUL-terminated string, keeping the NUL */
copy_z:
	test	%rdx, %rdx
	jz	cz_empty
	xor	%r9, %r9
cz_loop:
	movzbl	(%rdx,%r9), %eax
	mov	%al, (%rdi,%r9)
	test	%al, %al
	jz	cz_done
	inc	%r9
	mov	%rsi, %rax
	dec	%rax
	cmp	%rax, %r9
	jb	cz_loop
	movb	$0, (%rdi,%r9)
cz_done:
	ret
cz_empty:
	movb	$0, (%rdi)
	ret

/* put_uint(rcx n): the decimal digits of a number, for the error code nothing else names */
put_uint:
	push	%rbp
	mov	%rsp, %rbp
	sub	$0x30, %rsp
	lea	-8(%rbp), %rdi			/* digits are written backwards from here */
	mov	%rcx, %rax
	mov	$10, %r9
	xor	%r10, %r10
pu_loop:
	xor	%rdx, %rdx
	div	%r9
	add	$'0', %dl
	dec	%rdi
	mov	%dl, (%rdi)
	inc	%r10
	test	%rax, %rax
	jnz	pu_loop
	mov	%rdi, %rcx
	mov	%r10, %rdx
	call	puts
	leave
	ret

/* puts(rcx text, rdx chars) */
puts:
	push	%rbp
	mov	%rsp, %rbp
	and	$-16, %rsp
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

/* puts_z(rcx text): the same, for a string that ends in a NUL */
puts_z:
	push	%rbp
	mov	%rsp, %rbp
	mov	%rcx, %r10
	xor	%r11, %r11
pz_loop:
	cmpb	$0, (%r10,%r11)
	je	pz_done
	inc	%r11
	jmp	pz_loop
pz_done:
	mov	%r10, %rcx
	mov	%r11, %rdx
	call	puts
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

/* ---- the text ---- */
band:
	.ascii	"title=reg\n"
	.ascii	"summary=The settings store, read and written by a program: it parsed the line itself.\n"
	.ascii	"rule=1\n"
band_len = . - band

pre:	.ascii	"reg.exe, the line it was given: "
pre_len = . - pre

crlf:	.ascii	"\r\n"
sep:	.ascii	" = "
sep_len = . - sep
quo:	.ascii	"\""

l_list:	.ascii	"list"
l_get:	.ascii	"get"
l_set:	.ascii	"set"
l_del:	.ascii	"delete"
t_sz:	.ascii	"REG_SZ"
t_dw:	.ascii	"REG_DWORD"

wrote:	.ascii	"wrote "
wrote_len = . - wrote
removed:.ascii	"removed "
removed_len = . - removed
nokey:	.ascii	" is not in the store"
nokey_len = . - nokey
noent:	.ascii	" is not in the store; nothing was removed"
noent_len = . - noent
rc_bad:	.ascii	" is not a key this store takes: a key is a path and a name, like "
	.ascii	"Software\\Emberix\\Taskbar\\Dock"
rc_bad_len = . - rc_bad
rc_denied: .ascii " was refused: this program was not given the settings capability"
rc_denied_len = . - rc_denied
rc_big:	.ascii	" was refused: the value is longer than a value in this store"
rc_big_len = . - rc_big
rc_full: .ascii	" was refused: the store has room for 64 values and they are taken"
rc_full_len = . - rc_full
rc_other: .ascii " was refused, error "
rc_other_len = . - rc_other
badtype:.ascii	"reg: /t is REG_DWORD or REG_SZ"
badtype_len = . - badtype
empty:	.ascii	"the store is empty"
empty_len = . - empty
anykey:	.ascii	"\r\npress a key to give the screen back\r\n"
anykey_len = . - anykey
use:
	.ascii	"reg list [<path>]\r\n"
	.ascii	"reg get    <path> /v <name>\r\n"
	.ascii	"reg set    <path> /v <name> /d <data> [/t REG_DWORD|REG_SZ]\r\n"
	.ascii	"reg delete <path> /v <name>\r\n"
use_len = . - use
failed:	.ascii	"no console: another program owns the screen.\r\n"
failed_len = . - failed
