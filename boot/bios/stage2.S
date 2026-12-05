# SPDX-License-Identifier: Apache-2.0
# Emberix BIOS stage 2. Runs at 0000:8000 in real mode.
#
#   1. checks for a 64-bit CPU, enables A20
#   2. collects the E820 memory map and sets a linear 32 bpp VBE mode
#   3. loads the flat kernel image from disk to 0x200000 (via a low bounce buffer
#      and short protected-mode excursions, since real mode cannot address it)
#   4. builds identity page tables for the first 4 GiB, enters long mode and jumps
#      to the kernel with %rdi = 0x5000 (hand-off block), %rsi = "BIOS".
#
# Hand-off block layout: include/emberix/bios_handoff.h (offsets are ABI).
# Hand-written machine code is used for the far jumps and the 64-bit tail so the
# file assembles identically with `as --32` on any host.

	.intel_syntax noprefix
	.code16
	.text
	.global _start

	.equ H_BASE,        0x5000
	.equ H_MAGIC,       0x5000
	.equ H_E820_COUNT,  0x5004
	.equ H_BOOT_DRIVE,  0x5008
	.equ H_VBE_OK,      0x500C
	.equ H_KERNEL_PHYS, 0x5010
	.equ H_KERNEL_BYTES,0x5018
	.equ H_VBE_MODE,    0x5020
	.equ H_TSC,         0x5028
	.equ H_VBE_INFO,    0x5040
	.equ H_E820,        0x5200
	.equ KERNEL_ADDR,   0x200000
	.equ BOUNCE_ADDR,   0x20000
	.equ BOUNCE_SEG,    0x2000
	.equ PT_BASE,       0x10000
	.equ VBE_CTRL,      0x1000
	.equ VBE_SCRATCH,   0x1200

_start:
	jmp stage2_main
	.org 4
kernel_lba:   .long 0             # patched by tools/mkbiosimg.py
kernel_bytes: .long 0             # patched by tools/mkbiosimg.py

stage2_main:
	cli
	xor ax, ax
	mov ds, ax
	mov es, ax
	mov ss, ax
	mov sp, 0x7000
	cld
	mov [saved_dl], dl
	sti

	# Zero the hand-off block (0x5000 .. 0x5E00), then fill the basics.
	mov di, H_BASE
	mov cx, 0x0E00 / 4
	xor eax, eax
	rep stosd
	mov dword ptr [H_MAGIC], 0x58424D45          # "EMBX"
	movzx eax, byte ptr [saved_dl]
	mov [H_BOOT_DRIVE], eax
	rdtsc
	mov [H_TSC], eax
	mov [H_TSC + 4], edx
	mov eax, [kernel_bytes]
	mov [H_KERNEL_BYTES], eax
	mov dword ptr [H_KERNEL_PHYS], KERNEL_ADDR

	mov si, offset msg_banner
	call puts

	# --- CPU must support long mode ---
	mov eax, 0x80000000
	cpuid
	cmp eax, 0x80000001
	jb no_long_mode
	mov eax, 0x80000001
	cpuid
	test edx, 1 << 29
	jz no_long_mode

	call enable_a20
	call get_e820
	call vbe_setup
	call load_kernel

	mov si, offset msg_go
	call puts

	# --- enter protected mode, then long mode ---
	cli
	lgdt [gdt_desc]
	mov eax, cr0
	or eax, 1
	mov cr0, eax
	.byte 0x66, 0xEA                              # jmp 0x08:pm_final (32-bit offset)
	.long pm_final
	.word 0x08

# ---------------------------------------------------------------- errors
no_long_mode:
	mov si, offset msg_no64
	jmp die
fail_a20:
	mov si, offset msg_a20
	jmp die
fail_e820:
	mov si, offset msg_e820
	jmp die
fail_disk:
	mov si, offset msg_disk
die:
	call puts
1:	cli
	hlt
	jmp 1b

puts:                                             # SI = zero-terminated string
	lodsb
	test al, al
	jz 2f
	mov ah, 0x0E
	xor bx, bx
	mov bl, 7
	int 0x10
	jmp puts
2:	ret

# ---------------------------------------------------------------- A20
a20_test:                                         # returns AX=1 if A20 is on
	push ds
	push es
	push si
	push di
	xor ax, ax
	mov ds, ax
	mov ax, 0xFFFF
	mov es, ax
	mov si, 0x0500
	mov di, 0x0510
	mov bl, [si]
	mov bh, es:[di]
	mov byte ptr [si], 0x00
	mov byte ptr es:[di], 0xFF
	mov dl, [si]                                  # wraps to 0xFF if A20 is off
	mov [si], bl
	mov es:[di], bh
	xor ax, ax
	cmp dl, 0xFF
	je 1f
	inc ax
1:	pop di
	pop si
	pop es
	pop ds
	ret

enable_a20:
	call a20_test
	test ax, ax
	jnz 9f
	mov ax, 0x2401                                # BIOS service
	int 0x15
	call a20_test
	test ax, ax
	jnz 9f
	in al, 0x92                                   # fast A20 gate
	or al, 2
	and al, 0xFE
	out 0x92, al
	mov cx, 0x4000
2:	call a20_test
	test ax, ax
	jnz 9f
	loop 2b
	jmp fail_a20
9:	ret

# ---------------------------------------------------------------- E820
get_e820:
	xor ebx, ebx
	mov di, H_E820
	xor bp, bp
1:	mov eax, 0xE820
	mov edx, 0x534D4150                           # "SMAP"
	mov ecx, 24
	mov dword ptr [di + 20], 1                    # default: ACPI 3.0 "enabled" attribute
	int 0x15
	jc 3f
	cmp eax, 0x534D4150
	jne 3f
	jcxz 2f                                       # zero-length reply: skip
	inc bp
	add di, 24
	cmp bp, 128
	jae 3f
2:	test ebx, ebx
	jnz 1b
3:	movzx eax, bp
	mov [H_E820_COUNT], eax
	test bp, bp
	jz fail_e820
	ret

# ---------------------------------------------------------------- VBE
# Picks the largest linear 32 bpp direct-colour mode up to 1024x768 (>= 640 wide).
# Failure is not fatal: the kernel falls back to serial only.
vbe_setup:
	mov dword ptr [VBE_CTRL], 0x32454256          # "VBE2"
	mov ax, 0x4F00
	mov di, VBE_CTRL
	int 0x10
	cmp ax, 0x004F
	jne 9f
	cmp dword ptr [VBE_CTRL], 0x41534556          # "VESA"
	jne 9f
	mov ax, [VBE_CTRL + 0x0E]
	mov [ml_off], ax
	mov ax, [VBE_CTRL + 0x10]
	mov [ml_seg], ax
	mov word ptr [best_mode], 0
	mov dword ptr [best_area], 0
	mov word ptr [ml_count], 256
1:	dec word ptr [ml_count]
	jz 8f
	mov ax, [ml_seg]
	mov fs, ax
	mov si, [ml_off]
	mov cx, fs:[si]
	add word ptr [ml_off], 2
	cmp cx, 0xFFFF
	je 8f
	mov [cur_mode], cx
	mov ax, 0x4F01
	mov di, VBE_SCRATCH
	int 0x10
	cmp ax, 0x004F
	jne 1b
	mov ax, [VBE_SCRATCH]                         # attributes: supported, graphics, linear
	and ax, 0x0091
	cmp ax, 0x0091
	jne 1b
	cmp byte ptr [VBE_SCRATCH + 0x19], 32
	jne 1b
	cmp byte ptr [VBE_SCRATCH + 0x1B], 6          # direct colour
	jne 1b
	movzx eax, word ptr [VBE_SCRATCH + 0x12]
	movzx edx, word ptr [VBE_SCRATCH + 0x14]
	cmp eax, 1024
	ja 1b
	cmp edx, 768
	ja 1b
	cmp eax, 640
	jb 1b
	imul eax, edx
	cmp eax, [best_area]
	jbe 1b
	mov [best_area], eax
	mov ax, [cur_mode]
	mov [best_mode], ax
	jmp 1b
8:	mov cx, [best_mode]
	test cx, cx
	jz 9f
	mov ax, 0x4F01                                # keep the chosen mode's info for the kernel
	mov di, H_VBE_INFO
	int 0x10
	cmp ax, 0x004F
	jne 9f
	mov ax, 0x4F02
	mov bx, [best_mode]
	or bx, 0x4000                                 # linear framebuffer
	int 0x10
	cmp ax, 0x004F
	jne 9f
	movzx eax, word ptr [best_mode]
	mov [H_VBE_MODE], eax
	mov dword ptr [H_VBE_OK], 1
9:	ret

# ---------------------------------------------------------------- kernel load
load_kernel:
	mov eax, [kernel_bytes]
	test eax, eax
	jz fail_disk
	add eax, 511
	shr eax, 9
	mov [sectors_left], eax
	mov eax, [kernel_lba]
	mov [cur_lba], eax
	mov dword ptr [copy_dst], KERNEL_ADDR
1:	mov eax, [sectors_left]
	test eax, eax
	jz 9f
	cmp eax, 64
	jbe 2f
	mov eax, 64
2:	mov [dap_count], ax
	mov ecx, [cur_lba]
	mov [dap_lba], ecx
	mov si, offset dap
	mov dl, [saved_dl]
	mov ah, 0x42
	int 0x13
	jc fail_disk
	movzx eax, word ptr [dap_count]
	add [cur_lba], eax
	sub [sectors_left], eax
	shl eax, 7                                    # sectors * 512 / 4 = dwords
	mov [copy_dwords], eax
	call copy_high
	jmp 1b
9:	ret

# Copy copy_dwords dwords from the bounce buffer to copy_dst (above 1 MiB) via
# a brief excursion into 32-bit protected mode, then return to real mode.
copy_high:
	cli
	lgdt [gdt_desc]
	mov eax, cr0
	or eax, 1
	mov cr0, eax
	.byte 0x66, 0xEA                              # jmp 0x08:pm_copy
	.long pm_copy
	.word 0x08

	.code32
pm_copy:
	mov ax, 0x10
	mov ds, ax
	mov es, ax
	mov ss, ax
	mov esi, BOUNCE_ADDR
	mov edi, [copy_dst]
	mov ecx, [copy_dwords]
	cld
	rep movsd
	mov [copy_dst], edi
	.byte 0x66, 0xEA                              # jmp 0x18:pm16 (back to 16-bit code seg)
	.word pm16
	.word 0x18

	.code16
pm16:
	mov ax, 0x20                                  # 16-bit data segment, 64 KiB limit
	mov ds, ax
	mov es, ax
	mov ss, ax
	mov eax, cr0
	and eax, 0xFFFFFFFE
	mov cr0, eax
	.byte 0xEA                                    # jmp 0000:rm
	.word rm
	.word 0x0000
rm:
	xor ax, ax
	mov ds, ax
	mov es, ax
	mov ss, ax
	sti
	ret

# ---------------------------------------------------------------- long mode
	.code32
pm_final:
	mov ax, 0x10
	mov ds, ax
	mov es, ax
	mov ss, ax
	mov fs, ax
	mov gs, ax

	mov edi, PT_BASE                              # 6 zeroed pages: PML4, PDPT, 4 x PD
	xor eax, eax
	mov ecx, 6 * 4096 / 4
	cld
	rep stosd
	mov dword ptr [PT_BASE], PT_BASE + 0x1000 + 3
	mov dword ptr [PT_BASE + 0x1000 + 0x00], PT_BASE + 0x2000 + 3
	mov dword ptr [PT_BASE + 0x1000 + 0x08], PT_BASE + 0x3000 + 3
	mov dword ptr [PT_BASE + 0x1000 + 0x10], PT_BASE + 0x4000 + 3
	mov dword ptr [PT_BASE + 0x1000 + 0x18], PT_BASE + 0x5000 + 3
	mov edi, PT_BASE + 0x2000                     # 2048 x 2 MiB pages = 4 GiB identity map
	mov eax, 0x83                                 # present | writable | page-size
	mov ecx, 2048
1:	mov [edi], eax
	add edi, 8
	add eax, 0x200000
	loop 1b

	mov eax, cr4
	or eax, 0x20                                  # PAE
	mov cr4, eax
	mov eax, PT_BASE
	mov cr3, eax
	mov ecx, 0xC0000080                           # EFER
	rdmsr
	or eax, 0x100                                 # LME
	wrmsr
	mov eax, cr0
	or eax, 0x80000000                            # PG
	mov cr0, eax
	.byte 0xEA                                    # jmp 0x28:long_entry
	.long long_entry
	.word 0x28

long_entry:                                       # 64-bit code, hand-assembled
	.byte 0x66, 0xB8, 0x10, 0x00                  # mov ax, 0x10
	.byte 0x8E, 0xD8                              # mov ds, ax
	.byte 0x8E, 0xC0                              # mov es, ax
	.byte 0x8E, 0xD0                              # mov ss, ax
	.byte 0xBC                                    # mov esp, 0x7000
	.long 0x00007000
	.byte 0xBF                                    # mov edi, 0x5000  (hand-off block)
	.long 0x00005000
	.byte 0xBE                                    # mov esi, "BIOS"
	.long 0x534F4942
	.byte 0xB8                                    # mov eax, 0x200000 (kernel entry)
	.long 0x00200000
	.byte 0xFF, 0xE0                              # jmp rax

	.code16
# ---------------------------------------------------------------- data
	.balign 8
gdt:
	.quad 0x0000000000000000
	.quad 0x00CF9A000000FFFF                      # 0x08 code32 flat
	.quad 0x00CF92000000FFFF                      # 0x10 data32 flat
	.quad 0x00009A000000FFFF                      # 0x18 code16
	.quad 0x000092000000FFFF                      # 0x20 data16
	.quad 0x00AF9A000000FFFF                      # 0x28 code64
gdt_end:
gdt_desc:
	.word gdt_end - gdt - 1
	.long gdt

dap:
	.byte 0x10, 0
dap_count: .word 0
	.word 0x0000, BOUNCE_SEG
dap_lba:   .quad 0

saved_dl:      .byte 0
	.balign 4
sectors_left:  .long 0
cur_lba:       .long 0
copy_dst:      .long 0
copy_dwords:   .long 0
best_area:     .long 0
best_mode:     .word 0
cur_mode:      .word 0
ml_off:        .word 0
ml_seg:        .word 0
ml_count:      .word 0

msg_banner: .asciz "Emberix BIOS loader\r\n"
msg_go:     .asciz "Starting kernel...\r\n"
msg_no64:   .asciz "Emberix needs a 64-bit (x86-64) CPU.\r\n"
msg_a20:    .asciz "Emberix: cannot enable the A20 line.\r\n"
msg_e820:   .asciz "Emberix: BIOS gave no E820 memory map.\r\n"
msg_disk:   .asciz "Emberix: disk read error.\r\n"
