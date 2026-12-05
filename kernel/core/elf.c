/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "elf.h"

#define ET_EXEC 2
#define EM_X86_64 62
#define PT_LOAD 1
#define PF_X 1
#define PF_W 2
#define PF_R 4
#define USER_MAX 0x0000800000000000ULL     /* canonical lower half */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

const char *elf_err_str(enum elf_err e)
{
	switch (e) {
	case ELF_OK: return "ok";
	case ELF_E_SMALL: return "the file is smaller than an ELF header";
	case ELF_E_MAGIC: return "not an ELF file (bad magic)";
	case ELF_E_CLASS: return "not a 64-bit ELF file";
	case ELF_E_ENDIAN: return "not little-endian";
	case ELF_E_TYPE: return "not a static executable (ET_EXEC required)";
	case ELF_E_MACHINE: return "not an x86-64 program";
	case ELF_E_HEADER: return "a header field is the wrong size";
	case ELF_E_SEGMENTS: return "no loadable segments, or too many";
	case ELF_E_RANGE: return "a segment lies outside the file or outside user space";
	case ELF_E_ALIGN: return "a segment's address and file offset disagree on alignment";
	case ELF_E_WX: return "a segment is both writable and executable";
	case ELF_E_OVERLAP: return "two segments overlap or are out of order";
	case ELF_E_ENTRY: return "the entry point is not inside an executable segment";
	}
	return "unknown ELF error";
}

enum elf_err elf_parse(const void *data, size_t size, struct elf_image *out)
{
	const uint8_t *b = data;
	if (!b || size < 64)
		return ELF_E_SMALL;
	if (b[0] != 0x7F || b[1] != 'E' || b[2] != 'L' || b[3] != 'F')
		return ELF_E_MAGIC;
	if (b[4] != 2)
		return ELF_E_CLASS;
	if (b[5] != 1)
		return ELF_E_ENDIAN;
	if (b[6] != 1)
		return ELF_E_HEADER;                   /* ELF version */
	if (rd16(b + 16) != ET_EXEC)
		return ELF_E_TYPE;
	if (rd16(b + 18) != EM_X86_64)
		return ELF_E_MACHINE;
	if (rd16(b + 52) != 64 || rd16(b + 54) != 56)
		return ELF_E_HEADER;
	uint16_t phnum = rd16(b + 56);
	uint64_t phoff = rd64(b + 32);
	if (phnum == 0 || phnum > 32)
		return ELF_E_SEGMENTS;
	if (phoff > size || (uint64_t)phnum * 56 > size - phoff)
		return ELF_E_RANGE;

	memset(out, 0, sizeof(*out));
	out->entry = rd64(b + 24);
	uint64_t last_end = 0;
	for (uint16_t i = 0; i < phnum; i++) {
		const uint8_t *ph = b + phoff + (uint64_t)i * 56;
		if (rd32(ph) != PT_LOAD)
			continue;
		struct elf_segment s;
		s.flags = rd32(ph + 4);
		s.offset = rd64(ph + 8);
		s.vaddr = rd64(ph + 16);
		s.filesz = rd64(ph + 32);
		s.memsz = rd64(ph + 40);
		if (s.filesz > s.memsz || s.memsz == 0)
			return ELF_E_RANGE;
		if (s.offset > size || s.filesz > size - s.offset)
			return ELF_E_RANGE;
		if (s.vaddr >= USER_MAX || s.memsz > USER_MAX - s.vaddr)
			return ELF_E_RANGE;
		if ((s.vaddr & 0xFFF) != (s.offset & 0xFFF))
			return ELF_E_ALIGN;
		if ((s.flags & PF_W) && (s.flags & PF_X))
			return ELF_E_WX;
		if (s.vaddr < last_end)
			return ELF_E_OVERLAP;
		if (out->segments == ELF_MAX_SEGMENTS)
			return ELF_E_SEGMENTS;
		out->seg[out->segments++] = s;
		last_end = s.vaddr + s.memsz;
		out->end = last_end;
	}
	if (out->segments == 0)
		return ELF_E_SEGMENTS;

	bool entry_ok = false;
	for (unsigned i = 0; i < out->segments; i++) {
		const struct elf_segment *s = &out->seg[i];
		if ((s->flags & PF_X) && out->entry >= s->vaddr && out->entry < s->vaddr + s->memsz)
			entry_ok = true;
	}
	return entry_ok ? ELF_OK : ELF_E_ENTRY;
}
