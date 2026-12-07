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
	bool pe32;               /* a 32-bit image: the installer is one */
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

/*
 * Map a 32-bit image's sections from the file into a Cup at the image's own base, below 4 GiB:
 * each section's bytes at its RVA with that section's own permissions, and one range recorded
 * over the whole image. The kernel still never holds the program: a page at a time, from the
 * file into the frame, and nothing else. *pages is how many pages it mapped. No imports are
 * bound and no entry point is entered - this is the mapping, and only the mapping.
 */
struct cup;
bool pe_file_map_image(struct cup *c, int node, struct pe_file_info *out, uint32_t *pages,
                       const char **err);

/*
 * The proof that the mapping is the file: for every section, the first and last 16 bytes read
 * back through the Cup's own page tables are compared with the same bytes read from the file.
 * *checked is how many comparisons ran, *differ how many did not match. A section that the Cup
 * cannot translate counts as a difference, because a page that is not there is not the file.
 */
bool pe_file_verify_image(struct cup *c, int node, uint32_t *checked, uint32_t *differ,
                          const char **err);

#endif
