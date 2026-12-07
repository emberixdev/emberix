/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The PE reader: what a Windows image says about itself, checked before anything is mapped.
 *
 * This is the structure half of loading a real native library. A program may ship its own
 * DLLs next to its executable (app.exe + app.dll); those are real x86-64 PE files with real
 * sections, and they are loaded as native code, not as Cinder modules. Only the system
 * libraries come from Lua.
 *
 * Everything here is a pure function of the bytes: no allocation, no mapping, no I/O. The
 * reader validates as it goes, because a malformed image must be refused with a reason
 * instead of trusted until it faults. Where Windows is lenient the reader is lenient too
 * (sections may overlap, VirtualSize may exceed SizeOfRawData); where an image would make
 * the loader write outside itself or jump outside itself, it is refused.
 *
 * What it does not do: relocations, import resolution, mapping. Those are the loader's
 * (kernel/core/pe_load.c), and they only ever run on an image this reader accepted.
 */
#ifndef CORE_PE_H
#define CORE_PE_H
#include <emberix/types.h>

#define PE_DOS_MAGIC      0x5A4D      /* "MZ" */
#define PE_SIG            0x00004550  /* "PE\0\0" */
#define PE_MACHINE_AMD64  0x8664
#define PE_MACHINE_I386   0x014C
#define PE_OPT_MAGIC_32   0x010B
#define PE_OPT_MAGIC_64   0x020B
#define PE_MAX_SECTIONS   32
#define PE_MAX_DIRS       16

/* FileHeader.Characteristics */
#define PE_FILE_EXECUTABLE  0x0002
#define PE_FILE_DLL         0x2000
/* Section Characteristics */
#define PE_SCN_CODE         0x00000020
#define PE_SCN_DATA         0x00000040
#define PE_SCN_BSS          0x00000080
#define PE_SCN_MEM_EXECUTE  0x20000000
#define PE_SCN_MEM_READ     0x40000000
#define PE_SCN_MEM_WRITE    0x80000000

/* Data directory indexes worth naming. */
enum pe_dir {
	PE_DIR_EXPORT = 0, PE_DIR_IMPORT = 1, PE_DIR_RESOURCE = 2, PE_DIR_SECURITY = 4,
	PE_DIR_BASERELOC = 5,
	PE_DIR_TLS = 9, PE_DIR_IAT = 12, PE_DIR_DELAY_IMPORT = 13,
};

enum pe_err {
	PE_OK = 0,
	PE_E_TOO_SMALL,    /* not enough bytes for a DOS header */
	PE_E_DOS,          /* not "MZ" */
	PE_E_LFANEW,       /* e_lfanew points outside the file */
	PE_E_SIG,          /* not "PE\0\0" */
	PE_E_MACHINE,      /* not an x86-64 image */
	PE_E_OPT_SIZE,     /* optional header smaller than the fields it must hold */
	PE_E_OPT_MAGIC,    /* PE32 where PE32+ is required */
	PE_E_SECTIONS,     /* section count zero, too many, or table outside the file */
	PE_E_SECTION,      /* a section's raw data lies outside the file */
	PE_E_ALIGN,        /* alignments are zero, not powers of two, or inconsistent */
	PE_E_IMAGE,        /* a section does not fit the image, or the image is empty */
	PE_E_ENTRY,        /* the entry point is outside the image */
	PE_E_DIR,          /* a data directory lies outside the image */
	PE_E_NO_EXPORT,    /* the export directory has no such name or ordinal */
	PE_E_EXPORT,       /* the export directory is malformed */
	PE_E_FORWARDED,    /* the export is a forwarder to another library */
};
const char *pe_err_str(enum pe_err e);

struct pe_section {
	char name[9];              /* NUL-terminated copy of the 8-byte name */
	uint32_t rva;
	uint32_t vsize;            /* VirtualSize: bytes the section occupies in memory */
	uint32_t raw_off;
	uint32_t raw_size;
	uint32_t chars;
};

struct pe_image {
	const uint8_t *data;
	size_t size;                   /* bytes in `data`, which may be only the headers */
	size_t file_size;              /* the whole file's size: where an RVA is backed from */

	uint16_t machine;
	uint16_t section_count;
	uint16_t opt_magic;
	uint32_t characteristics;
	uint32_t timestamp;
	bool dll;
	bool pe32;                     /* PE32 (a 32-bit program): the other optional-header layout */

	uint64_t image_base;
	uint32_t entry_rva;
	uint32_t image_size;
	uint32_t headers_size;
	uint32_t section_align;
	uint32_t file_align;
	uint16_t subsystem;
	uint32_t dir_count;
	uint32_t dir_rva[PE_MAX_DIRS];
	uint32_t dir_size[PE_MAX_DIRS];

	struct pe_section sec[PE_MAX_SECTIONS];
};

/*
 * Parse and validate. On PE_OK the image struct describes the file; on any other result the
 * struct's contents are unspecified and the caller must not map anything.
 */
enum pe_err pe_parse(struct pe_image *img, const void *data, size_t size);

/*
 * Parse the headers of an image whose bytes were read into a buffer of `size` while the file
 * itself is `file_size` long: section data is checked against the file, the headers against the
 * buffer. A loader that holds one page of headers needs this, or a section past that page reads as
 * a corrupt image.
 */
enum pe_err pe_parse_file(struct pe_image *img, const void *data, size_t size, size_t file_size);

/* Which data directory the last parse refused, or -1. The index, so a caller can name it. */
int pe_last_bad_dir(void);

/*
 * Map an RVA range to a file offset. Returns UINT32_MAX when the range is not backed by file
 * bytes: outside the headers and outside every section's raw data. len may be 0 to ask only
 * where the first byte lives.
 */
#define PE_OFF_NONE 0xFFFFFFFFu
uint32_t pe_rva_to_off(const struct pe_image *img, uint32_t rva, uint32_t len);

/* The section holding an RVA, or NULL. */
const struct pe_section *pe_section_of(const struct pe_image *img, uint32_t rva);

/* A data directory: its file offset and size, or PE_OFF_NONE and 0 when absent. */
uint32_t pe_dir_off(const struct pe_image *img, enum pe_dir d, uint32_t *size);

/*
 * Look up an export by name (case-sensitive, as Windows does) or by ordinal. On PE_OK *rva is
 * the exported code's RVA. A forwarder returns PE_E_FORWARDED with *fwd_rva pointing at the
 * "DLL.Function" string and *fwd_len its length.
 */
enum pe_err pe_export_find(const struct pe_image *img, const char *name, size_t len,
                           uint32_t *rva, uint32_t *fwd_rva, uint32_t *fwd_len);
enum pe_err pe_export_by_ordinal(const struct pe_image *img, uint32_t ordinal, uint32_t *rva,
                                 uint32_t *fwd_rva, uint32_t *fwd_len);
uint32_t pe_export_count(const struct pe_image *img);
/* The image's own name from the export directory ("app.dll"), or NULL. */
const char *pe_export_name(const struct pe_image *img, size_t *len);

#endif
