/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The PE reader, on an image built here byte by byte.
 *
 * The test does not need a Windows toolchain: it writes a minimal but honest x86-64 DLL -
 * DOS header, PE signature, COFF header, PE32+ optional header, one section, an export
 * directory with two named exports and one forwarder - and then breaks it in every way the
 * loader must refuse, checking that each break is reported as the fault it is.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/core/pe.h"
#include "harness.h"

#define FILE_SIZE 0x600

/* Where everything sits in the image this test builds. */
#define OFF_LFANEW    0x3C
#define OFF_COFF      0x44
#define OFF_OPT       0x58
#define OFF_SEC       0x148
#define OPT_ENTRY     (OFF_OPT + 16)
#define OPT_BASE      (OFF_OPT + 24)
#define OPT_SALIGN    (OFF_OPT + 32)
#define OPT_FALIGN    (OFF_OPT + 36)
#define OPT_IMGSIZE   (OFF_OPT + 56)
#define OPT_HDRSIZE   (OFF_OPT + 60)
#define OPT_SUBSYS    (OFF_OPT + 68)
#define OPT_NDIRS     (OFF_OPT + 108)
#define OPT_DIRS      (OFF_OPT + 112)
#define SEC_VSIZE     (OFF_SEC + 8)
#define SEC_RVA       (OFF_SEC + 12)
#define SEC_RAWSIZE   (OFF_SEC + 16)
#define SEC_RAWPTR    (OFF_SEC + 20)
#define SEC_CHARS     (OFF_SEC + 36)
#define EXP_OFF       0x400       /* file offset of RVA 0x1000 */
#define EXP_NFUNCS    (EXP_OFF + 20)
#define EXP_NNAMES    (EXP_OFF + 24)
#define EXP_FUNCS     (EXP_OFF + 28)
#define EXP_NAMES     (EXP_OFF + 32)
#define EXP_ORDS      (EXP_OFF + 36)
#define EXP_DIRSIZE   (OPT_DIRS + 4)

static uint8_t good[FILE_SIZE];

static void w8(uint8_t *b, uint32_t off, uint8_t v) { b[off] = v; }
static void w16(uint8_t *b, uint32_t off, uint16_t v)
{
	b[off] = (uint8_t)(v & 0xFF);
	b[off + 1] = (uint8_t)(v >> 8);
}
static void w32(uint8_t *b, uint32_t off, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		b[off + i] = (uint8_t)((v >> (8 * i)) & 0xFF);
}
static void w64(uint8_t *b, uint32_t off, uint64_t v)
{
	w32(b, off, (uint32_t)v);
	w32(b, off + 4, (uint32_t)(v >> 32));
}
static void wstr(uint8_t *b, uint32_t off, const char *s)
{
	while (*s)
		b[off++] = (uint8_t)*s++;
	b[off] = 0;
}

/* ---------- the good image ---------- */
static void build(void)
{
	memset(good, 0, sizeof(good));
	w8(good, 0, 'M');
	w8(good, 1, 'Z');
	w32(good, OFF_LFANEW, 0x40);

	w32(good, 0x40, 0x00004550);            /* "PE\0\0" */
	w16(good, OFF_COFF, PE_MACHINE_AMD64);  /* Machine */
	w16(good, OFF_COFF + 2, 1);             /* NumberOfSections */
	w32(good, OFF_COFF + 4, 0x65432100);    /* TimeDateStamp */
	w16(good, OFF_COFF + 16, 0xF0);         /* SizeOfOptionalHeader */
	w16(good, OFF_COFF + 18, 0x2022);       /* EXECUTABLE | LARGE_ADDRESS_AWARE | DLL */

	w16(good, OFF_OPT, PE_OPT_MAGIC_64);
	w32(good, OPT_ENTRY, 0);                /* a DLL needs no entry point */
	w64(good, OPT_BASE, 0x180000000ull);
	w32(good, OPT_SALIGN, 0x1000);
	w32(good, OPT_FALIGN, 0x200);
	w32(good, OPT_IMGSIZE, 0x2000);
	w32(good, OPT_HDRSIZE, 0x400);
	w16(good, OPT_SUBSYS, 3);
	w32(good, OPT_NDIRS, 16);
	/* export directory: RVA 0x1000, 0x100 bytes */
	w32(good, OPT_DIRS + PE_DIR_EXPORT * 8, 0x1000);
	w32(good, EXP_DIRSIZE, 0x100);

	/* one section: .rdata at RVA 0x1000, 0x200 raw bytes at file offset 0x400 */
	wstr(good, OFF_SEC, ".rdata");
	w32(good, SEC_VSIZE, 0x200);
	w32(good, SEC_RVA, 0x1000);
	w32(good, SEC_RAWSIZE, 0x200);
	w32(good, SEC_RAWPTR, 0x400);
	w32(good, SEC_CHARS, PE_SCN_DATA | PE_SCN_MEM_READ);

	/* the export directory, at RVA 0x1000 */
	w32(good, EXP_OFF + 12, 0x1040);   /* Name */
	w32(good, EXP_OFF + 16, 1);        /* Base */
	w32(good, EXP_NFUNCS, 3);          /* three slots */
	w32(good, EXP_NNAMES, 2);          /* two of them named */
	w32(good, EXP_FUNCS, 0x1050);
	w32(good, EXP_NAMES, 0x1060);
	w32(good, EXP_ORDS, 0x1068);

	wstr(good, 0x440, "app.dll");
	w32(good, 0x450, 0x1140);          /* slot 0: Alpha */
	w32(good, 0x454, 0x1150);          /* slot 1: Beta */
	w32(good, 0x458, 0x1090);          /* slot 2: a forwarder string */
	w32(good, 0x460, 0x1070);
	w32(good, 0x464, 0x1078);
	w16(good, 0x468, 0);
	w16(good, 0x46A, 1);
	wstr(good, 0x470, "Alpha");
	wstr(good, 0x478, "Beta");
	wstr(good, 0x490, "OTHER.Func");
}

/*
 * The same image in the other optional-header layout: PE32, a 32-bit program. It puts ImageBase in
 * four bytes at +28 and the data directories at +96, with the count at +92. The optional header
 * keeps its size here, so the section table stays where it is and only the fields move.
 */
static uint8_t good32[FILE_SIZE];

static void build32(void)
{
	memcpy(good32, good, FILE_SIZE);
	w16(good32, OFF_COFF, PE_MACHINE_I386);
	w16(good32, OFF_OPT, PE_OPT_MAGIC_32);
	memset(good32 + OFF_OPT + 24, 0, 8);          /* BaseOfData and ImageBase */
	w32(good32, OFF_OPT + 28, 0x400000);
	memset(good32 + OFF_OPT + 96, 0, 16 * 8);     /* the directories start here, not at 112 */
	w32(good32, OFF_OPT + 96 + PE_DIR_EXPORT * 8, 0x1000);
	w32(good32, OFF_OPT + 96 + PE_DIR_EXPORT * 8 + 4, 0x100);
	memset(good32 + OFF_OPT + 108, 0, 4);         /* where PE32+ keeps its directory count */
	w32(good32, OFF_OPT + 92, 16);                /* where PE32 keeps it */
}

static uint8_t *fresh(void)
{
	uint8_t *b = malloc(FILE_SIZE);
	if (!b) {
		fprintf(stderr, "  out of memory\n");
		exit(1);
	}
	memcpy(b, good, FILE_SIZE);
	return b;
}

int main(void)
{
	struct pe_image img;
	build();

	/* ---------- the good image ---------- */
	enum pe_err e = pe_parse(&img, good, FILE_SIZE);
	CHECK(e == PE_OK);
	if (e != PE_OK) {
		fprintf(stderr, "  %s\n", pe_err_str(e));
		TEST_DONE();
	}
	CHECK(img.machine == PE_MACHINE_AMD64);
	CHECK(img.section_count == 1);
	CHECK(img.dll);
	CHECK(img.opt_magic == PE_OPT_MAGIC_64);
	CHECK(img.image_base == 0x180000000ull);
	CHECK(img.entry_rva == 0);
	CHECK(img.image_size == 0x2000);
	CHECK(img.headers_size == 0x400);
	CHECK(img.section_align == 0x1000);
	CHECK(img.file_align == 0x200);
	CHECK(img.subsystem == 3);
	CHECK(img.dir_count == 16);
	CHECK_STR(img.sec[0].name, ".rdata");
	CHECK(img.sec[0].rva == 0x1000);
	CHECK(img.sec[0].vsize == 0x200);
	CHECK(img.sec[0].raw_off == 0x400);
	CHECK(img.sec[0].raw_size == 0x200);

	/* ---------- the other layout: a PE32 image, a 32-bit program ---------- */
	build32();
	e = pe_parse(&img, good32, FILE_SIZE);
	CHECK(e == PE_OK);
	if (e != PE_OK)
		fprintf(stderr, "  PE32: %s\n", pe_err_str(e));
	CHECK(img.pe32);
	CHECK(img.machine == PE_MACHINE_I386);
	CHECK(img.opt_magic == PE_OPT_MAGIC_32);
	CHECK(img.image_base == 0x400000);
	CHECK(img.dir_count == 16);
	CHECK(img.dir_rva[PE_DIR_EXPORT] == 0x1000);
	CHECK(img.dir_size[PE_DIR_EXPORT] == 0x100);
	CHECK_STR(img.sec[0].name, ".rdata");
	CHECK(img.sec[0].rva == 0x1000);
	CHECK(img.sec[0].raw_off == 0x400);

	{
		/* a 32-bit image with no base, and one whose base is not 64 KiB aligned */
		uint8_t *p32 = malloc(FILE_SIZE);
		memcpy(p32, good32, FILE_SIZE);
		w32(p32, OFF_OPT + 28, 0);
		CHECK(pe_parse(&img, p32, FILE_SIZE) == PE_E_IMAGE);
		memcpy(p32, good32, FILE_SIZE);
		w32(p32, OFF_OPT + 28, 0x400800);
		CHECK(pe_parse(&img, p32, FILE_SIZE) == PE_E_IMAGE);
		free(p32);
	}

	/* back to the 64-bit image: the checks below are about its export directory */
	e = pe_parse(&img, good, FILE_SIZE);
	CHECK(e == PE_OK);

	/* ---------- RVA to file offset ---------- */
	CHECK(pe_rva_to_off(&img, 0x1000, 0) == 0x400);
	CHECK(pe_rva_to_off(&img, 0x1080, 4) == 0x480);
	CHECK(pe_rva_to_off(&img, 0x1FF, 1) == 0x1FF);       /* inside the headers */
	CHECK(pe_rva_to_off(&img, 0x1000, 0x200) == 0x400);  /* the whole section */
	CHECK(pe_rva_to_off(&img, 0x1000, 0x201) == PE_OFF_NONE);
	CHECK(pe_rva_to_off(&img, 0x1FF0, 4) == PE_OFF_NONE); /* inside the image, not the file */
	CHECK(pe_rva_to_off(&img, 0x2000, 0) == PE_OFF_NONE);
	CHECK(pe_rva_to_off(&img, 0xFFFFFFFFu, 0) == PE_OFF_NONE);
	CHECK(pe_section_of(&img, 0x1000) == &img.sec[0]);
	CHECK(pe_section_of(&img, 0x11FF) == &img.sec[0]);
	CHECK(pe_section_of(&img, 0x2000) == NULL);
	CHECK(pe_section_of(&img, 0x10) == NULL);

	/* ---------- data directories ---------- */
	uint32_t dsz = 0;
	CHECK(pe_dir_off(&img, PE_DIR_EXPORT, &dsz) == 0x400);
	CHECK(dsz == 0x100);
	CHECK(pe_dir_off(&img, PE_DIR_IMPORT, &dsz) == PE_OFF_NONE);
	CHECK(dsz == 0);

	/* ---------- exports ---------- */
	uint32_t rva = 0, fwd = 0, fwd_len = 0;
	CHECK(pe_export_find(&img, "Alpha", 5, &rva, &fwd, &fwd_len) == PE_OK);
	CHECK(rva == 0x1140);
	CHECK(pe_export_find(&img, "Beta", 4, &rva, &fwd, &fwd_len) == PE_OK);
	CHECK(rva == 0x1150);
	/* names are case-sensitive, as GetProcAddress is */
	CHECK(pe_export_find(&img, "alpha", 5, &rva, &fwd, &fwd_len) == PE_E_NO_EXPORT);
	CHECK(pe_export_find(&img, "Gamma", 5, &rva, &fwd, &fwd_len) == PE_E_NO_EXPORT);
	CHECK(pe_export_find(&img, "Alph", 4, &rva, &fwd, &fwd_len) == PE_E_NO_EXPORT);
	CHECK(pe_export_find(&img, "AlphaX", 6, &rva, &fwd, &fwd_len) == PE_E_NO_EXPORT);
	/* the third slot has no name: reachable by ordinal only, and it is a forwarder */
	CHECK(pe_export_by_ordinal(&img, 3, &rva, &fwd, &fwd_len) == PE_E_FORWARDED);
	CHECK(fwd == 0x1090);
	CHECK(fwd_len == 10);
	CHECK(pe_export_by_ordinal(&img, 1, &rva, &fwd, &fwd_len) == PE_OK);
	CHECK(rva == 0x1140);
	CHECK(pe_export_by_ordinal(&img, 0, &rva, &fwd, &fwd_len) == PE_E_NO_EXPORT);
	CHECK(pe_export_by_ordinal(&img, 99, &rva, &fwd, &fwd_len) == PE_E_NO_EXPORT);
	CHECK(pe_export_count(&img) == 3);
	size_t nlen = 0;
	const char *nm = pe_export_name(&img, &nlen);
	CHECK(nm != NULL && nlen == 7 && memcmp(nm, "app.dll", 7) == 0);

	/* ---------- every way the image can be wrong ---------- */
	uint8_t *b;
#define RESET() do { b = fresh(); } while (0)
#define PARSE() (e = pe_parse(&img, b, FILE_SIZE))
#define CHECK_ERR(want) do { \
	PARSE(); \
	CHECK(e == (want)); \
	if (e != (want)) { \
		fprintf(stderr, "    got %s\n", pe_err_str(e)); \
	} \
	free(b); \
} while (0)

	RESET();
	CHECK(pe_parse(&img, b, 0x10) == PE_E_TOO_SMALL);
	CHECK(pe_parse(&img, NULL, FILE_SIZE) == PE_E_TOO_SMALL);
	free(b);

	RESET();
	w8(b, 0, 'Z');
	CHECK_ERR(PE_E_DOS);

	RESET();
	w32(b, OFF_LFANEW, 0x7FFFFFF0);
	CHECK_ERR(PE_E_LFANEW);

	RESET();
	w32(b, OFF_LFANEW, 0);
	CHECK_ERR(PE_E_LFANEW);

	RESET();
	w32(b, 0x40, 0x00004551);
	CHECK_ERR(PE_E_SIG);

	RESET();
	w16(b, OFF_COFF, PE_MACHINE_I386);
	CHECK_ERR(PE_E_MACHINE);

	RESET();
	w16(b, OFF_COFF, 0xAA64);
	CHECK_ERR(PE_E_MACHINE);

	/* a 32-bit header under a 64-bit machine is a mismatch, not a magic this reader rejects */
	RESET();
	w16(b, OFF_OPT, PE_OPT_MAGIC_32);
	CHECK_ERR(PE_E_MACHINE);

	RESET();
	w16(b, OFF_OPT, 0x0207);
	CHECK_ERR(PE_E_OPT_MAGIC);

	RESET();
	w16(b, OFF_COFF + 16, 0x40);
	CHECK_ERR(PE_E_OPT_SIZE);

	RESET();
	w16(b, OFF_COFF + 2, 0);
	CHECK_ERR(PE_E_SECTIONS);

	RESET();
	w16(b, OFF_COFF + 2, PE_MAX_SECTIONS + 1);
	CHECK_ERR(PE_E_SECTIONS);

	RESET();
	w16(b, OFF_COFF + 2, 20);   /* the table then runs past the headers */
	CHECK_ERR(PE_E_SECTIONS);

	RESET();
	w32(b, SEC_RAWPTR, 0x7F000000);
	CHECK_ERR(PE_E_SECTION);

	RESET();
	w32(b, SEC_RAWPTR, 0x100);  /* raw data inside the headers */
	CHECK_ERR(PE_E_SECTION);

	RESET();
	w32(b, OPT_SALIGN, 0x900);  /* not a power of two */
	CHECK_ERR(PE_E_ALIGN);

	RESET();
	w32(b, OPT_FALIGN, 0);
	CHECK_ERR(PE_E_ALIGN);

	RESET();
	w32(b, OPT_FALIGN, 0x2000); /* file alignment above section alignment */
	CHECK_ERR(PE_E_ALIGN);

	RESET();
	w32(b, OPT_SALIGN, 0x800);  /* small alignment requires equal file alignment */
	CHECK_ERR(PE_E_ALIGN);

	RESET();
	w32(b, OPT_IMGSIZE, 0);
	CHECK_ERR(PE_E_IMAGE);

	RESET();
	w32(b, SEC_VSIZE, 0x10000); /* the section leaves the image */
	CHECK_ERR(PE_E_IMAGE);

	RESET();
	w32(b, OPT_ENTRY, 0x5000);
	CHECK_ERR(PE_E_ENTRY);

	RESET();
	w32(b, OPT_ENTRY, 0x800);   /* inside the image but in no section */
	CHECK_ERR(PE_E_ENTRY);

	RESET();
	w32(b, OPT_DIRS + PE_DIR_EXPORT * 8, 0x90000000);
	CHECK_ERR(PE_E_DIR);

	RESET();
	w32(b, EXP_DIRSIZE, 0x10);
	PARSE();
	CHECK(e == PE_OK);          /* the image is fine, the directory is not */
	CHECK(pe_export_find(&img, "Alpha", 5, &rva, &fwd, &fwd_len) == PE_E_EXPORT);
	free(b);

	RESET();
	w32(b, EXP_NNAMES, 0x100000);
	PARSE();
	CHECK(e == PE_OK);
	CHECK(pe_export_find(&img, "Alpha", 5, &rva, &fwd, &fwd_len) == PE_E_EXPORT);
	free(b);

	RESET();
	w32(b, EXP_NAMES, 0x90000000);
	PARSE();
	CHECK(e == PE_OK);
	CHECK(pe_export_find(&img, "Alpha", 5, &rva, &fwd, &fwd_len) == PE_E_EXPORT);
	free(b);

	/* an image with no export directory at all answers "no such export", not a fault */
	RESET();
	w32(b, OPT_DIRS + PE_DIR_EXPORT * 8, 0);
	PARSE();
	CHECK(e == PE_OK);
	CHECK(pe_export_find(&img, "Alpha", 5, &rva, &fwd, &fwd_len) == PE_E_NO_EXPORT);
	CHECK(pe_export_count(&img) == 0);
	CHECK(pe_export_name(&img, &nlen) == NULL);
	free(b);

	/* an executable (no DLL flag) parses just as well: the flag is reported, not enforced */
	RESET();
	w16(b, OFF_COFF + 18, 0x0022);
	PARSE();
	CHECK(e == PE_OK);
	CHECK(!img.dll);
	free(b);

	/* regressions from tests/fuzz_parsers.c: the 40-byte export directory header
	   was read straight out of the file buffer even when it ran past the end
	   (ASan heap-buffer-overflow). Two shapes: the RVA lands in the section but
	   the header does not fit inside it, and the file itself ends inside it. */
	RESET();
	w32(b, OPT_DIRS + PE_DIR_EXPORT * 8, 0x11F0);
	PARSE();
	CHECK(e == PE_OK);
	CHECK(pe_export_find(&img, "Alpha", 5, &rva, &fwd, &fwd_len) == PE_E_EXPORT);
	CHECK(pe_export_count(&img) == 0);
	free(b);

	b = malloc(EXP_OFF + 16);
	memcpy(b, good, EXP_OFF + 16);
	e = pe_parse(&img, b, EXP_OFF + 16);
	if (e == PE_OK) {
		CHECK(pe_export_find(&img, "Alpha", 5, &rva, &fwd, &fwd_len) == PE_E_EXPORT);
		CHECK(pe_export_count(&img) == 0);
	}
	free(b);

	TEST_DONE();
}
