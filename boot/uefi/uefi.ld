/* SPDX-License-Identifier: Apache-2.0 */
/* Position-independent loader image at RVA 0x1000; tools/elf2efi.py turns each
 * PT_LOAD into a PE section and the R_X86_64_RELATIVE relocs into a .reloc table. */
PHDRS
{
	text PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(6);
	dyn  PT_DYNAMIC;
}

SECTIONS
{
	. = 0x1000;
	.text : { *(.text .text.*) } :text

	. = ALIGN(0x1000);
	.data : {
		*(.rodata .rodata.*)
		*(.data .data.*)
		*(.got .got.plt)
	} :data
	.dynamic : { *(.dynamic) } :data :dyn
	.rela.dyn : { *(.rela .rela.*) } :data
	.dynsym : { *(.dynsym) } :data
	.dynstr : { *(.dynstr) } :data
	.hash : { *(.hash) *(.gnu.hash) } :data
	.bss : { *(.bss .bss.*) *(COMMON) } :data

	/DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) *(.interp) }
}
