/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pe.h"

/* ---------- little-endian reads that do not care about alignment ---------- */
static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
	return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static bool pow2(uint32_t v)
{
	return v != 0 && (v & (v - 1)) == 0;
}

const char *pe_err_str(enum pe_err e)
{
	switch (e) {
	case PE_OK: return "ok";
	case PE_E_TOO_SMALL: return "shorter than a DOS header";
	case PE_E_DOS: return "not an MZ executable";
	case PE_E_LFANEW: return "the PE header offset points outside the file";
	case PE_E_SIG: return "no PE signature";
	case PE_E_MACHINE: return "not an x86 or x86-64 image";
	case PE_E_OPT_SIZE: return "optional header too small";
	case PE_E_OPT_MAGIC: return "32-bit image where a 64-bit one is required";
	case PE_E_SECTIONS: return "bad section count or section table outside the file";
	case PE_E_SECTION: return "a section's data lies outside the file";
	case PE_E_ALIGN: return "bad or inconsistent section and file alignment";
	case PE_E_IMAGE: return "a section does not fit the image";
	case PE_E_ENTRY: return "entry point outside the image";
	case PE_E_DIR: return "a data directory lies outside the image";
	case PE_E_NO_EXPORT: return "no such export";
	case PE_E_EXPORT: return "malformed export directory";
	case PE_E_FORWARDED: return "export is forwarded to another library";
	}
	return "?";
}

uint32_t pe_rva_to_off(const struct pe_image *img, uint32_t rva, uint32_t len)
{
	if (!img || !img->data)
		return PE_OFF_NONE;
	if (rva < img->headers_size) {
		if ((uint64_t)rva + len > img->headers_size || (uint64_t)rva + len > img->size)
			return PE_OFF_NONE;
		return rva;
	}
	for (uint32_t i = 0; i < img->section_count; i++) {
		const struct pe_section *s = &img->sec[i];
		uint32_t mem = s->vsize > s->raw_size ? s->vsize : s->raw_size;
		if (rva < s->rva || (uint64_t)rva + len > (uint64_t)s->rva + mem)
			continue;
		uint32_t delta = rva - s->rva;
		/* only the part of a section that exists in the file has an offset */
		if ((uint64_t)delta + len > s->raw_size)
			return PE_OFF_NONE;
		uint64_t off = (uint64_t)s->raw_off + delta;
		if (off + len > (img->file_size ? img->file_size : img->size))
			return PE_OFF_NONE;
		return (uint32_t)off;
	}
	return PE_OFF_NONE;
}

const struct pe_section *pe_section_of(const struct pe_image *img, uint32_t rva)
{
	if (!img)
		return NULL;
	for (uint32_t i = 0; i < img->section_count; i++) {
		const struct pe_section *s = &img->sec[i];
		uint32_t mem = s->vsize > s->raw_size ? s->vsize : s->raw_size;
		if (rva >= s->rva && (uint64_t)rva < (uint64_t)s->rva + mem)
			return s;
	}
	return NULL;
}

uint32_t pe_dir_off(const struct pe_image *img, enum pe_dir d, uint32_t *size)
{
	if (size)
		*size = 0;
	if (!img || (unsigned)d >= img->dir_count)
		return PE_OFF_NONE;
	if (img->dir_rva[d] == 0)
		return PE_OFF_NONE;
	uint32_t off = pe_rva_to_off(img, img->dir_rva[d], 0);
	if (off == PE_OFF_NONE)
		return PE_OFF_NONE;
	if (size)
		*size = img->dir_size[d];
	return off;
}

/* Which directory the last parse refused, -1 when none. A refusal has to name the thing it
 * refused: "a data directory lies outside the image" sent me hunting through three other
 * causes, and every one of them was a different quantity in the wrong units. */
static int last_bad_dir = -1;

int pe_last_bad_dir(void)
{
	return last_bad_dir;
}

static enum pe_err parse_into(struct pe_image *img, const void *data, size_t size,
                              size_t file_size)
{
	const uint8_t *b = (const uint8_t *)data;
	if (!img)
		return PE_E_TOO_SMALL;
	memset(img, 0, sizeof(*img));
	if (!b || size < 0x40)
		return PE_E_TOO_SMALL;
	img->data = b;
	img->size = size;
	/* after the memset above, which would otherwise wipe it: the file's size, not the buffer's */
	img->file_size = file_size;
	last_bad_dir = -1;

	if (rd16(b) != PE_DOS_MAGIC)
		return PE_E_DOS;
	uint32_t lfanew = rd32(b + 0x3C);
	if (lfanew < 0x40 || (uint64_t)lfanew + 24 > size)
		return PE_E_LFANEW;
	if (rd32(b + lfanew) != PE_SIG)
		return PE_E_SIG;

	const uint8_t *coff = b + lfanew + 4;
	img->machine = rd16(coff);
	img->section_count = rd16(coff + 2);
	img->timestamp = rd32(coff + 4);
	uint16_t opt_size = rd16(coff + 16);
	img->characteristics = rd16(coff + 18);
	img->dll = (img->characteristics & PE_FILE_DLL) != 0;

	if (img->machine != PE_MACHINE_AMD64 && img->machine != PE_MACHINE_I386)
		return PE_E_MACHINE;
	if (img->section_count == 0 || img->section_count > PE_MAX_SECTIONS)
		return PE_E_SECTIONS;

	/* Two optional-header layouts, and the machine has to agree with the one that is there. The
	 * smallest of the two is 96 bytes, so that is what has to be present before the magic can
	 * even be read. */
	if (opt_size < 96)
		return PE_E_OPT_SIZE;
	uint64_t opt_off = (uint64_t)lfanew + 24;
	if (opt_off + opt_size > size)
		return PE_E_OPT_SIZE;
	const uint8_t *opt = b + opt_off;
	img->opt_magic = rd16(opt);
	bool pe32;
	if (img->opt_magic == PE_OPT_MAGIC_32)
		pe32 = true;
	else if (img->opt_magic == PE_OPT_MAGIC_64)
		pe32 = false;
	else
		return PE_E_OPT_MAGIC;
	if ((img->machine == PE_MACHINE_I386) != pe32)
		return PE_E_MACHINE;          /* a 32-bit machine with a 64-bit header, or the reverse */
	img->pe32 = pe32;
	const uint32_t need = pe32 ? 96u : 112u;
	if (opt_size < need)
		return PE_E_OPT_SIZE;

	img->entry_rva = rd32(opt + 16);
	/* PE32 keeps ImageBase where PE32+ puts its low half, but it is four bytes, and everything
	 * after it shifts by four: the data directories start at 96 instead of 112. */
	img->image_base = pe32 ? rd32(opt + 28) : rd64(opt + 24);
	img->section_align = rd32(opt + 32);
	img->file_align = rd32(opt + 36);
	img->image_size = rd32(opt + 56);
	img->headers_size = rd32(opt + 60);
	img->subsystem = rd16(opt + 68);
	uint32_t ndirs = rd32(opt + (pe32 ? 92u : 108u));

	/* A 32-bit program lives below 4 GiB, and an image base above that is not one this system
	 * can run: say so here, where the image is still just a file. */
	if (pe32 && (img->image_base == 0 || img->image_base >= 0x100000000ull ||
		     (img->image_base & 0xFFFF) != 0))
		return PE_E_IMAGE;

	if (!pow2(img->section_align) || !pow2(img->file_align))
		return PE_E_ALIGN;
	if (img->file_align > img->section_align)
		return PE_E_ALIGN;
	/* Windows' own rule for small section alignment */
	if (img->section_align < 0x1000 && img->file_align != img->section_align)
		return PE_E_ALIGN;
	if (img->image_size == 0 || img->image_size > 0x40000000u)
		return PE_E_IMAGE;

	if (ndirs > PE_MAX_DIRS)
		ndirs = PE_MAX_DIRS;
	if (ndirs > 0 && (uint64_t)need + (uint64_t)ndirs * 8 > opt_size)
		return PE_E_OPT_SIZE;
	img->dir_count = ndirs;
	for (uint32_t i = 0; i < ndirs; i++) {
		img->dir_rva[i] = rd32(opt + need + i * 8);
		img->dir_size[i] = rd32(opt + need + i * 8 + 4);
	}

	/* the section table follows the optional header, inside the headers */
	uint64_t sec_off = opt_off + opt_size;
	if (sec_off + (uint64_t)img->section_count * 40 > size)
		return PE_E_SECTIONS;
	if (sec_off + (uint64_t)img->section_count * 40 > img->headers_size &&
	    img->headers_size != 0)
		return PE_E_SECTIONS;
	if (img->headers_size > size)
		return PE_E_SECTIONS;

	for (uint32_t i = 0; i < img->section_count; i++) {
		const uint8_t *sh = b + sec_off + (uint64_t)i * 40;
		struct pe_section *s = &img->sec[i];
		for (unsigned k = 0; k < 8; k++)
			s->name[k] = (char)sh[k];
		s->name[8] = '\0';
		s->vsize = rd32(sh + 8);
		s->rva = rd32(sh + 12);
		s->raw_size = rd32(sh + 16);
		s->raw_off = rd32(sh + 20);
		s->chars = rd32(sh + 36);

		if (s->raw_size > 0) {
			if ((uint64_t)s->raw_off + s->raw_size > file_size)
				return PE_E_SECTION;
			if (s->raw_off < img->headers_size)
				return PE_E_SECTION;
		}
		uint32_t mem = s->vsize > s->raw_size ? s->vsize : s->raw_size;
		if (mem == 0)
			continue;
		if (s->rva == 0 && s->raw_size != 0)
			return PE_E_SECTION;
		if ((uint64_t)s->rva + mem > img->image_size)
			return PE_E_IMAGE;
	}

	/* the entry point must land inside the image, when there is one */
	if (img->entry_rva != 0) {
		if (img->entry_rva >= img->image_size)
			return PE_E_ENTRY;
		if (!pe_section_of(img, img->entry_rva))
			return PE_E_ENTRY;
	}

	for (uint32_t i = 0; i < img->dir_count; i++) {
		if (img->dir_rva[i] == 0)
			continue;
		/* Directory 4 is the certificate table, and its "RVA" is a file offset into the
		 * file's tail, not an address in the image. The one exception in the format, and
		 * the installer uses it: its certificate sits at file offset 0x5c33c0, past the end
		 * of a 0x20000-byte image, which is not a directory outside the image at all. */
		if (i == PE_DIR_SECURITY) {
			if ((uint64_t)img->dir_rva[i] + img->dir_size[i] > file_size) {
				last_bad_dir = (int)i;
				return PE_E_DIR;
			}
			continue;
		}
		if (img->dir_rva[i] >= img->image_size) {
			last_bad_dir = (int)i;
			return PE_E_DIR;
		}
		if ((uint64_t)img->dir_rva[i] + img->dir_size[i] > img->image_size) {
			last_bad_dir = (int)i;
			return PE_E_DIR;
		}
		if (pe_rva_to_off(img, img->dir_rva[i], 0) == PE_OFF_NONE) {
			last_bad_dir = (int)i;
			return PE_E_DIR;
		}
	}
	return PE_OK;
}

/* ---------- exports ---------- */
struct pe_export_dir {
	uint32_t name_rva;
	uint32_t base;
	uint32_t nfuncs;
	uint32_t nnames;
	uint32_t funcs_off;
	uint32_t names_off;
	uint32_t ords_off;
	uint32_t dir_rva;
	uint32_t dir_size;
};

static enum pe_err export_dir(const struct pe_image *img, struct pe_export_dir *d)
{
	uint32_t sz = 0;
	uint32_t off = pe_dir_off(img, PE_DIR_EXPORT, &sz);
	if (off == PE_OFF_NONE)
		return PE_E_NO_EXPORT;
	if (sz < 40)
		return PE_E_EXPORT;
	/* the 40-byte header must be file bytes: a directory may start in the file and run off
	 * its end, and pe_dir_off only proved the first byte was there */
	if ((uint64_t)off + 40 > img->size ||
	    pe_rva_to_off(img, img->dir_rva[PE_DIR_EXPORT], 40) == PE_OFF_NONE)
		return PE_E_EXPORT;
	const uint8_t *p = img->data + off;
	d->name_rva = rd32(p + 12);
	d->base = rd32(p + 16);
	d->nfuncs = rd32(p + 20);
	d->nnames = rd32(p + 24);
	d->dir_rva = img->dir_rva[PE_DIR_EXPORT];
	d->dir_size = sz;
	/* a sane export table is far smaller than this; a bigger count is a corrupt file */
	if (d->nfuncs > 0x10000 || d->nnames > 0x10000 || d->nnames > d->nfuncs + 0x10000)
		return PE_E_EXPORT;
	uint32_t funcs = rd32(p + 28);
	uint32_t names = rd32(p + 32);
	uint32_t ords = rd32(p + 36);
	d->funcs_off = d->nfuncs ? pe_rva_to_off(img, funcs, d->nfuncs * 4) : PE_OFF_NONE;
	d->names_off = d->nnames ? pe_rva_to_off(img, names, d->nnames * 4) : PE_OFF_NONE;
	d->ords_off = d->nnames ? pe_rva_to_off(img, ords, d->nnames * 2) : PE_OFF_NONE;
	if (d->nfuncs && d->funcs_off == PE_OFF_NONE)
		return PE_E_EXPORT;
	if (d->nnames && (d->names_off == PE_OFF_NONE || d->ords_off == PE_OFF_NONE))
		return PE_E_EXPORT;
	return PE_OK;
}

/* One exported function slot: a code RVA, or a forwarder string inside the export section. */
static enum pe_err export_slot(const struct pe_image *img, const struct pe_export_dir *d,
                               uint32_t index, uint32_t *rva, uint32_t *fwd_rva,
                               uint32_t *fwd_len)
{
	if (index >= d->nfuncs)
		return PE_E_NO_EXPORT;
	uint32_t frva = rd32(img->data + d->funcs_off + index * 4);
	if (frva == 0)
		return PE_E_NO_EXPORT;
	if (frva >= d->dir_rva && (uint64_t)frva < (uint64_t)d->dir_rva + d->dir_size) {
		/* a forwarder: "OTHERDLL.Function" stored in the export section */
		uint32_t off = pe_rva_to_off(img, frva, 1);
		if (off == PE_OFF_NONE)
			return PE_E_EXPORT;
		uint32_t limit = (uint32_t)img->size - off;
		uint32_t n = 0;
		while (n < limit && n < 256 && img->data[off + n] != '\0')
			n++;
		if (n == 0 || n >= limit)
			return PE_E_EXPORT;
		if (fwd_rva)
			*fwd_rva = frva;
		if (fwd_len)
			*fwd_len = n;
		return PE_E_FORWARDED;
	}
	if (frva >= img->image_size)
		return PE_E_EXPORT;
	if (rva)
		*rva = frva;
	return PE_OK;
}

enum pe_err pe_export_find(const struct pe_image *img, const char *name, size_t len,
                           uint32_t *rva, uint32_t *fwd_rva, uint32_t *fwd_len)
{
	struct pe_export_dir d;
	if (rva)
		*rva = 0;
	if (fwd_rva)
		*fwd_rva = 0;
	if (fwd_len)
		*fwd_len = 0;
	if (!img || !name || len == 0 || len > 512)
		return PE_E_NO_EXPORT;
	enum pe_err e = export_dir(img, &d);
	if (e != PE_OK)
		return e;
	for (uint32_t i = 0; i < d.nnames; i++) {
		uint32_t nrv = rd32(img->data + d.names_off + i * 4);
		uint32_t off = pe_rva_to_off(img, nrv, 1);
		if (off == PE_OFF_NONE)
			return PE_E_EXPORT;
		uint32_t limit = (uint32_t)img->size - off;
		uint32_t n = 0;
		while (n < limit && n < 512 && img->data[off + n] != '\0')
			n++;
		if (n != len || memcmp(img->data + off, name, len) != 0)
			continue;
		uint32_t ord = rd16(img->data + d.ords_off + i * 2);
		return export_slot(img, &d, ord, rva, fwd_rva, fwd_len);
	}
	return PE_E_NO_EXPORT;
}

enum pe_err pe_export_by_ordinal(const struct pe_image *img, uint32_t ordinal, uint32_t *rva,
                                 uint32_t *fwd_rva, uint32_t *fwd_len)
{
	struct pe_export_dir d;
	if (rva)
		*rva = 0;
	if (fwd_rva)
		*fwd_rva = 0;
	if (fwd_len)
		*fwd_len = 0;
	if (!img)
		return PE_E_NO_EXPORT;
	enum pe_err e = export_dir(img, &d);
	if (e != PE_OK)
		return e;
	if (ordinal < d.base)
		return PE_E_NO_EXPORT;
	return export_slot(img, &d, ordinal - d.base, rva, fwd_rva, fwd_len);
}

uint32_t pe_export_count(const struct pe_image *img)
{
	struct pe_export_dir d;
	if (!img || export_dir(img, &d) != PE_OK)
		return 0;
	return d.nfuncs;
}

const char *pe_export_name(const struct pe_image *img, size_t *len)
{
	struct pe_export_dir d;
	if (len)
		*len = 0;
	if (!img || export_dir(img, &d) != PE_OK || d.name_rva == 0)
		return NULL;
	uint32_t off = pe_rva_to_off(img, d.name_rva, 1);
	if (off == PE_OFF_NONE)
		return NULL;
	const char *s = (const char *)(img->data + off);
	uint32_t limit = (uint32_t)img->size - off;
	uint32_t n = 0;
	while (n < limit && n < 512 && s[n])
		n++;
	if (n == 0 || n >= limit)
		return NULL;
	if (len)
		*len = n;
	return s;
}

/*
 * The two entry points. An image read whole passes its own length as the file size; an image whose
 * headers were read into a page passes the real file's size, so a section that lives past the
 * header buffer is not mistaken for one that lives past the file.
 */
enum pe_err pe_parse(struct pe_image *img, const void *data, size_t size)
{
	return parse_into(img, data, size, size);
}

enum pe_err pe_parse_file(struct pe_image *img, const void *data, size_t size, size_t file_size)
{
	return parse_into(img, data, size, file_size);
}
