/* The 32-bit program's layout. The addresses here are the ones the program will run at, base
 * included: a 32-bit program reaches its import table with an absolute address (`call *0x4030A0`),
 * so the table's link address has to be its run address. The 64-bit script can say 0x30A0 because
 * that program uses RIP-relative references and the PE writer's base is added by nothing.
 *
 * The image base is 0x400000 and the code sits at RVA 0x1000, so .text is at 0x401000 and the
 * import tables are at the addresses the PE writer fills in: 0x4030A0, 0x403160, and so on. */
SECTIONS
{
	. = 0x401000;
	.text : { *(.text) }
	. = 0x402000;
	.data : { *(.data) }
	. = 0x4030A0;
	.iat : { *(.iat) }
	. = 0x403160;
	.iat2 : { *(.iat2) }
	. = 0x403220;
	.iat3 : { *(.iat3) }
	. = 0x4032E0;
	.iat4 : { *(.iat4) }
}
