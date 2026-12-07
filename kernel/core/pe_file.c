/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pe_file.h"
#include "pe.h"
#include "../fs/vfs.h"

/* The headers are read here and nowhere else: this buffer is the only part of a program's file
 * the kernel ever holds, and it is a fixed page of .bss, not an allocation that grows with the
 * program. */
static uint8_t hdr[PE_FILE_HDR_MAX];

bool pe_file_probe(int node, struct pe_file_info *out, const char **err)
{
	if (!out || node < 0) {
		if (err)
			*err = "no such file";
		return false;
	}
	size_t size = vfs_size(node);
	if (size < 0x40) {
		if (err)
			*err = "the file is too small to be a program";
		return false;
	}
	size_t want = size < PE_FILE_HDR_MAX ? size : PE_FILE_HDR_MAX;
	size_t got = vfs_read(node, 0, hdr, want);
	if (got != want) {
		if (err)
			*err = "the headers could not be read";
		return false;
	}
	struct pe_image img;
	enum pe_err e = pe_parse(&img, hdr, got);
	if (e != PE_OK) {
		if (err)
			*err = pe_err_str(e);
		return false;
	}
	out->file_size = (uint32_t)size;
	out->machine = img.machine;
	out->sections = img.section_count;
	out->opt_magic = img.opt_magic;
	out->subsystem = img.subsystem;
	out->image_base = img.image_base;
	out->image_size = img.image_size;
	out->entry_rva = img.entry_rva;
	out->headers_size = img.headers_size;
	out->section_align = img.section_align;
	out->file_align = img.file_align;
	return true;
}
