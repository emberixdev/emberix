/* The program's own layout, so the assembler can work out RIP-relative distances to the import
 * address table the PE writer puts at RVA 0x30A0: the code at 0x1000, the IAT at 0x30A0. Only
 * .text goes into the image; the .iat section exists here so `call *iat+8(%rip)` is a symbol
 * reference and not an absolute number. */
SECTIONS
{
	. = 0x1000;
	.text : { *(.text) }
	. = 0x2000;
	.data : { *(.data) }
	. = 0x30A0;
	.iat : { *(.iat) }
	. = 0x3160;
	.iat2 : { *(.iat2) }
	. = 0x3220;
	.iat3 : { *(.iat3) }
	. = 0x32E0;
	.iat4 : { *(.iat4) }
}
