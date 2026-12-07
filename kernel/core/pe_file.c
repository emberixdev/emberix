/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pe_file.h"
#include "pe.h"
#include "../fs/vfs.h"
#include "cup.h"
#include "../mm/vmm.h"
#include "../mm/pmm.h"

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
	enum pe_err e = pe_parse_file(&img, hdr, got, size);
	if (e != PE_OK) {
		if (err)
			*err = pe_err_str(e);
		return false;
	}
	out->file_size = (uint32_t)size;
	out->machine = img.machine;
	out->sections = img.section_count;
	out->opt_magic = img.opt_magic;
	out->pe32 = img.pe32;
	out->subsystem = img.subsystem;
	out->image_base = img.image_base;
	out->image_size = img.image_size;
	out->entry_rva = img.entry_rva;
	out->headers_size = img.headers_size;
	out->section_align = img.section_align;
	out->file_align = img.file_align;
	return true;
}

bool pe_file_map_image(struct cup *c, int node, struct pe_file_info *out, uint32_t *pages,
                       const char **err)
{
	const char *dummy = "";
	if (!err)
		err = &dummy;
	if (!c || node < 0) {
		*err = "no such file";
		return false;
	}
	size_t size = vfs_size(node);
	size_t want = size < PE_FILE_HDR_MAX ? size : PE_FILE_HDR_MAX;
	if (vfs_read(node, 0, hdr, want) != want) {
		*err = "the headers could not be read";
		return false;
	}
	struct pe_image img;
	enum pe_err e = pe_parse_file(&img, hdr, want, size);
	if (e != PE_OK) {
		*err = pe_err_str(e);
		return false;
	}
	if (!img.pe32) {
		*err = "not a 32-bit image: this path maps PE32 only";
		return false;
	}
	if (img.image_base & (PAGE_SIZE - 1)) {
		*err = "the image base is not page aligned";
		return false;
	}
	uint32_t np = 0;
	for (uint32_t i = 0; i < img.section_count; i++) {
		const struct pe_section *s = &img.sec[i];
		if (s->raw_size == 0)
			continue;
		uint32_t pg = s->rva & (PAGE_SIZE - 1);
		if (s->raw_off < pg) {
			*err = "a section's raw data starts before the page it maps";
			return false;
		}
		uint64_t va = img.image_base + (uint64_t)(s->rva - pg);
		size_t foff = (size_t)(s->raw_off - pg);
		size_t len = (size_t)s->raw_size + pg;
		uint64_t flags = VM_P | VM_U;
		if (s->chars & PE_SCN_MEM_WRITE)
			flags |= VM_W;
		if (!(s->chars & PE_SCN_MEM_EXECUTE))
			flags |= VM_NX;
		if (!cup_map_file_at(c, node, va, foff, len, flags, err))
			return false;
		np += (uint32_t)((len + PAGE_SIZE - 1) / PAGE_SIZE);
	}
	if (!cup_add_range(c, img.image_base, img.image_base + img.image_size, VM_P | VM_U)) {
		*err = "too many ranges for this Cup";
		return false;
	}
	if (pages)
		*pages = np;
	if (out)
		(void)pe_file_probe(node, out, err);
	return true;
}

bool pe_file_verify_image(struct cup *c, int node, uint32_t *checked, uint32_t *differ,
                          const char **err)
{
	const char *dummy = "";
	if (!err)
		err = &dummy;
	if (checked)
		*checked = 0;
	if (differ)
		*differ = 0;
	if (!c || node < 0) {
		*err = "no such file";
		return false;
	}
	size_t size = vfs_size(node);
	size_t want = size < PE_FILE_HDR_MAX ? size : PE_FILE_HDR_MAX;
	if (vfs_read(node, 0, hdr, want) != want) {
		*err = "the headers could not be read";
		return false;
	}
	struct pe_image img;
	enum pe_err e = pe_parse(&img, hdr, want);
	if (e != PE_OK) {
		*err = pe_err_str(e);
		return false;
	}
	uint32_t n = 0, bad = 0;
	for (uint32_t i = 0; i < img.section_count; i++) {
		const struct pe_section *s = &img.sec[i];
		if (s->raw_size < 16)
			continue;
		/* two probes per section: the first 16 bytes and the last 16 bytes */
		uint32_t offs[2] = { 0, s->raw_size - 16 };
		for (int k = 0; k < 2; k++) {
			uint8_t from_file[16];
			if (vfs_read(node, s->raw_off + offs[k], from_file, 16) != 16) {
				bad++;
				continue;
			}
			uint64_t va = img.image_base + s->rva + offs[k];
			uint64_t pa = 0, fl = 0;
			n++;
			if (!vmm_translate(&c->space, va, &pa, &fl)) {
				bad++;
				continue;
			}
			if (memcmp((const void *)pmm_p2v(pa), from_file, 16) != 0)
				bad++;
		}
	}
	if (checked)
		*checked = n;
	if (differ)
		*differ = bad;
	return true;
}
