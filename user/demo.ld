/* SPDX-License-Identifier: Apache-2.0 */
/* The first program's layout: everything at the Cup's user base, 512 GiB. */
ENTRY(_start)
SECTIONS
{
	. = 0x8000000000;
	.text   : { *(.text*) }
	. = ALIGN(0x1000);
	.rodata : { *(.rodata*) }
	. = ALIGN(0x1000);
	.data   : { *(.data*) }
	.bss    : { *(.bss*) *(COMMON) }
}
