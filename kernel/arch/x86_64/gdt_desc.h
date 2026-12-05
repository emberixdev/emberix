/* SPDX-License-Identifier: Apache-2.0
 *
 * The GDT descriptors as macros, so the kernel and the host test build the same table from
 * the same numbers. Nothing here runs: it is pure encoding.
 */
#ifndef ARCH_GDT_DESC_H
#define ARCH_GDT_DESC_H
#include <emberix/types.h>

#define GDT_ACCESS_KCODE    0x9A   /* present, DPL 0, code, non-conforming, readable */
#define GDT_ACCESS_KDATA    0x92   /* present, DPL 0, data, writable */
#define GDT_ACCESS_UCODE32  0xFA   /* present, DPL 3, code, readable */
#define GDT_ACCESS_UDATA    0xF2   /* present, DPL 3, data, writable */
#define GDT_ACCESS_UCODE64  0xFA   /* same as UCODE32; the flags below decide 64-bit */
#define GDT_ACCESS_TSS      0x89   /* present, DPL 0, available 64-bit TSS */

#define GDT_FLAGS_LONG      0xA    /* L=1, D=0: 64-bit code segment */
#define GDT_FLAGS_PROT32    0xC    /* L=0, D=1: 32-bit segment (code or data) */

/* limit 4 KiB pages, base 0 for every code and data segment: flat. */
#define GDT_LIMIT_FLAT      0xFFFFFULL

/* One 8-byte descriptor: limit, base, access byte, flags nibble. */
#define GDT_DESC(limit, base, access, flags) \
	(((uint64_t)(limit) & 0xFFFFULL) | \
	 (((uint64_t)(base) & 0xFFFFFFULL) << 16) | \
	 ((uint64_t)(access) << 40) | \
	 ((((uint64_t)(limit) >> 16) & 0xFULL) << 48) | \
	 (((uint64_t)(flags) & 0xFULL) << 52) | \
	 ((((uint64_t)(base) >> 24) & 0xFFULL) << 56))

#define GDT_DESC_FLAT(access, flags) GDT_DESC(GDT_LIMIT_FLAT, 0, access, flags)

#endif
