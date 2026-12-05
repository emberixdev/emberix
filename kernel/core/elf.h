/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Static ELF64 reader for the loader. Pure: it reads a byte buffer and fills a small,
 * validated list of loadable segments, so every check can be fuzzed on the host.
 *
 * Deliberately narrow: ET_EXEC, x86-64, little endian, at most 8 PT_LOAD segments, no
 * interpreter, no relocations, no dynamic linking. Anything else is refused with a reason
 * rather than half-loaded, because a half-loaded program is a crash waiting to happen.
 */
#ifndef CORE_ELF_H
#define CORE_ELF_H
#include <emberix/types.h>

#define ELF_MAX_SEGMENTS 8

struct elf_segment {
	uint64_t vaddr, memsz, filesz, offset;
	uint32_t flags;           /* PF_X, PF_W, PF_R */
};

struct elf_image {
	uint64_t entry;
	uint64_t end;             /* highest vaddr + memsz */
	unsigned segments;
	struct elf_segment seg[ELF_MAX_SEGMENTS];
};

enum elf_err {
	ELF_OK = 0, ELF_E_SMALL, ELF_E_MAGIC, ELF_E_CLASS, ELF_E_ENDIAN, ELF_E_TYPE, ELF_E_MACHINE,
	ELF_E_HEADER, ELF_E_SEGMENTS, ELF_E_RANGE, ELF_E_ALIGN, ELF_E_WX, ELF_E_OVERLAP, ELF_E_ENTRY,
};
const char *elf_err_str(enum elf_err e);
enum elf_err elf_parse(const void *data, size_t size, struct elf_image *out);

#endif
