/* SPDX-License-Identifier: Apache-2.0 */
/*
 * A PE image that lives in a file, not in memory.
 *
 * The loader this belongs to never holds a program's bytes: it reads the headers, maps the
 * pages a section covers, and reads the file straight into those pages through the kernel's
 * window on each frame. This header is the first step of that - describe the image from its
 * headers alone, so the mapping step knows what it is about to map.
 */
#ifndef CORE_PE_FILE_H
#define CORE_PE_FILE_H
#include <emberix/types.h>

/* Enough for the DOS stub, the PE header and the section table of any image we load. The
 * installer's headers are 0x400 bytes; this is generous and costs one page of .bss. */
#define PE_FILE_HDR_MAX 8192u

struct pe_file_info {
	uint32_t file_size;      /* the file's size on disk */
	uint16_t machine;        /* 0x014C is i386, the only machine this machine runs */
	uint16_t sections;
	uint16_t opt_magic;      /* 0x010B is PE32 */
	uint16_t subsystem;
	uint64_t image_base;
	uint32_t image_size;
	uint32_t entry_rva;
	uint32_t headers_size;
	uint32_t section_align;
	uint32_t file_align;
};

/* Read the headers from the file and describe the image. No pages are mapped and nothing is
 * copied into a Cup: on false, `err` names what the reader refused. */
bool pe_file_probe(int node, struct pe_file_info *out, const char **err);

#endif
