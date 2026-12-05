# SPDX-License-Identifier: Apache-2.0
# Emberix BIOS stage 1 (MBR, 512 bytes). Loads stage 2 (16 sectors from LBA 1)
# to 0000:8000 with INT 13h extensions and jumps to it with DL = boot drive.
	.intel_syntax noprefix
	.code16
	.text
	.global _start
_start:
	cli
	xor ax, ax
	mov ds, ax
	mov es, ax
	mov ss, ax
	mov sp, 0x7C00
	push ax                       # normalise CS:IP to 0000:xxxx (some BIOSes use 07C0:0000)
	push offset 1f
	retf
1:	sti
	cld
	mov [boot_drive], dl

	mov ah, 0x41                  # INT 13h extensions present?
	mov bx, 0x55AA
	int 0x13
	jc fail_ext
	cmp bx, 0xAA55
	jne fail_ext

	mov si, offset dap
	mov dl, [boot_drive]
	mov ah, 0x42                  # extended read
	int 0x13
	jc fail_read

	mov dl, [boot_drive]
	mov ax, 0x8000
	jmp ax

fail_ext:
	mov si, offset msg_ext
	jmp fail
fail_read:
	mov si, offset msg_read
fail:
	mov ah, 0x0E
	xor bx, bx
2:	lodsb
	test al, al
	jz 3f
	int 0x10
	jmp 2b
3:	cli
	hlt
	jmp 3b

boot_drive: .byte 0
msg_ext:  .asciz "Emberix: BIOS lacks INT13 extensions\r\n"
msg_read: .asciz "Emberix: cannot read stage 2\r\n"

	.balign 4
dap:                              # disk address packet
	.byte 0x10, 0
	.word 16                      # sectors (STAGE2_SECTORS in tools/mkbiosimg.py)
	.word 0x8000, 0x0000          # offset, segment
	.quad 1                       # starting LBA

	.org 510
	.word 0xAA55
