/* SPDX-License-Identifier: Apache-2.0 */
/* Physical == virtual until Milestone 2 introduces the higher-half map. */
ENTRY(_start)

PHDRS
{
	text   PT_LOAD FLAGS(5);   /* R X */
	rodata PT_LOAD FLAGS(4);   /* R   */
	data   PT_LOAD FLAGS(6);   /* R W */
}

SECTIONS
{
	. = 0x200000;
	__kernel_start = .;

	__text_start = .;
	.text : { KEEP(*(.text.boot)) *(.text .text.*) } :text
	__text_end = .;

	. = ALIGN(4096);
	__rodata_start = .;
	.rodata : { *(.rodata .rodata.*) } :rodata
	__rodata_end = .;

	. = ALIGN(4096);
	__data_start = .;
	.data : { *(.data .data.*) } :data

	/* .bss must stay last: the BIOS flat binary ends before it. */
	.bss (NOLOAD) : {
		/* the one read/write/execute arena: Win32 programs run from here (see core/win32.c) */
		. = ALIGN(4096);
		__pexec_start = .;
		. += 128K;
		__pexec_end = .;
		. = ALIGN(16);
		__bss_start = .;
		*(.bss .bss.*) *(COMMON)
		. = ALIGN(16);
		__bss_end = .;
	} :data

	. = ALIGN(4096);
	__kernel_end = .;

	/DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) *(.gnu*) }
}
