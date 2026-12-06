/* SPDX-License-Identifier: Apache-2.0
 *
 * A program that never stops and never faults: it jumps to itself forever. Nothing here is a
 * bug - the point is a Cup that is alive, scheduled, and will not respond to anything. It is the
 * test for the kernel's kill: the escape hatch has to take the screen back and end the Cup, and
 * a Cup that dies on its own would prove neither.
 *
 * It imports ExitProcess and never calls it, so the image is a well-formed PE with one import.
 */
	.section .iat, "aw", @progbits
	.globl iat
iat:	.space 8

	.text
	.globl _start
_start:
	jmp	_start
