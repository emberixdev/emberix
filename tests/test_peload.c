/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Mapping a real PE image: pages, access, relocations, imports and thunks.
 *
 * The image is the one tools/mkpedll.py builds, embedded in the test as bytes. The test maps
 * it into a real address space built by the real page-table code over a real (arena-backed)
 * physical allocator, then reads the mapped bytes back through the page tables and checks:
 *
 *   - every page has the access its section asked for, and no page is writable and executable
 *   - the 64-bit absolute addresses inside the image were relocated to the load base
 *   - the import table holds the address of a generated thunk
 *   - the thunk bytes are exactly the ones the loader is supposed to emit
 *   - every way a load can fail fails with the right reason and leaves nothing mapped
 */
#include <string.h>
#include <stdlib.h>
#include <kernel.h>
#include "../kernel/mm/pmm.h"
#include "../kernel/mm/vmm.h"
#include "../kernel/core/cup.h"
#include "../kernel/core/pe.h"
#include "../kernel/core/pe_load.h"
#include "../kernel/core/dll.h"
#include "harness.h"

#define ARENA (16 * MIB)
#define LOAD_BASE (USER_BASE + 0x40000000ULL)   /* deliberately not the preferred base */

/* where things sit in the test DLL: written by the generator, so this cannot drift from it */
#include "testdll_layout.h"

#define DLL_IAT_RVA      TESTDLL_IAT_RVA
#define DLL_INT_RVA      TESTDLL_INT_RVA
#define DLL_DATA_PTR_RVA TESTDLL_DATA_PTR_RVA
#define DLL_DATA_VAL_RVA TESTDLL_DATA_VAL_RVA
#define DLL_IMPORT_DESC  TESTDLL_IMPORT_DESC_RVA
#define DLL_DLLNAME_RVA  TESTDLL_DLLNAME_RVA
#define DLL_HINTNAME_RVA TESTDLL_HINTNAME_RVA
#define DLL_EXPORT_RVA   TESTDLL_EXPORT_RVA
#define DLL_RELOC_RVA    TESTDLL_RELOC_RVA

/* the file offset of an RVA inside .rdata, for patching the image in the test */
#define RDATA_RVA 0x2000
#define RDATA_RAW 0x600
#define FO(rva) ((rva) - RDATA_RVA + RDATA_RAW)

extern const uint8_t builtin_testdll[];
extern const size_t builtin_testdll_size;

static struct vmm_space space;
static unsigned hook_calls;
static size_t fake_stub(const char *m, size_t ml, const char *f, size_t fl, uint8_t *code, size_t cap)
{
	(void)m; (void)ml; (void)f; (void)fl;
	static const uint8_t b[6] = { 0x57, 0x56, 0xB8, 0x34, 0x12, 0xC3 };
	hook_calls++;
	if (cap < sizeof(b))
		return 0;
	memcpy(code, b, sizeof(b));
	return sizeof(b);
}
static size_t decline_stub(const char *m, size_t ml, const char *f, size_t fl, uint8_t *code, size_t cap)
{
	(void)m; (void)ml; (void)f; (void)fl; (void)code; (void)cap;
	return 0;
}

static bool peek(struct vmm_space *s, uint64_t va, void *dst, size_t n)
{
	uint64_t pa = 0, fl = 0;
	if (!vmm_translate(s, va, &pa, &fl))
		return false;
	memcpy(dst, pmm_p2v(pa), n);
	return true;
}

static uint64_t peek64(struct vmm_space *s, uint64_t va)
{
	uint64_t v = 0;
	if (!peek(s, va, &v, 8))
		return 0xDEADBEEFDEADBEEFULL;
	return v;
}

static bool mapped(struct vmm_space *s, uint64_t va)
{
	uint64_t pa = 0, fl = 0;
	return vmm_translate(s, va, &pa, &fl);
}

static uint64_t flags_of(struct vmm_space *s, uint64_t va)
{
	uint64_t pa = 0, fl = 0;
	if (!vmm_translate(s, va, &pa, &fl))
		return 0;
	return fl;
}

static void w32(uint8_t *b, uint32_t off, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		b[off + i] = (uint8_t)((v >> (8 * i)) & 0xFF);
}

static uint8_t *dll_copy(void)
{
	uint8_t *b = malloc(builtin_testdll_size);
	if (!b) {
		fprintf(stderr, "  out of memory\n");
		exit(1);
	}
	memcpy(b, builtin_testdll, builtin_testdll_size);
	return b;
}

/* A PE32 image built by hand: two sections, no imports, and one absolute address in .text that a
 * HIGHLOW relocation has to fix up. It is built here rather than generated because the generator
 * produces one image for the 64-bit path, and the width is the whole point of this one. */
static void w16(uint8_t *b, uint32_t off, uint16_t v)
{
	b[off] = (uint8_t)(v & 0xFF);
	b[off + 1] = (uint8_t)((v >> 8) & 0xFF);
}

static uint8_t *pe32_image(size_t *out_size, unsigned reloc_type, bool with_relocs,
			   bool with_imports)
{
	size_t sz = 0x600;
	uint8_t *b = calloc(1, sz);
	if (!b)
		return NULL;
	b[0] = 'M'; b[1] = 'Z';
	w32(b, 0x3C, 0x40);                       /* e_lfanew */
	memcpy(b + 0x40, "PE\0\0", 4);
	w16(b, 0x44, 0x014C);                     /* machine: i386 */
	w16(b, 0x46, 2);                          /* two sections */
	w16(b, 0x54, 0xE0);                       /* size of the PE32 optional header */
	w16(b, 0x56, 0x0102);                     /* executable image, 32-bit */
	uint32_t o = 0x58;                        /* the optional header */
	w16(b, o + 0, 0x010B);                    /* PE32 */
	w32(b, o + 4, 0x200);                     /* size of code */
	w32(b, o + 8, 0x200);                     /* size of initialised data */
	w32(b, o + 16, 0x1000);                   /* entry point */
	w32(b, o + 20, 0x1000);                   /* base of code */
	w32(b, o + 24, 0x2000);                   /* base of data */
	w32(b, o + 28, 0x00400000);               /* image base: deliberately not the load base */
	w32(b, o + 32, 0x1000);                   /* section alignment */
	w32(b, o + 36, 0x200);                    /* file alignment */
	w16(b, o + 40, 4);                        /* OS version */
	w16(b, o + 48, 4);                        /* subsystem version */
	w32(b, o + 56, 0x3000);                   /* size of image */
	w32(b, o + 60, 0x200);                    /* size of headers */
	w16(b, o + 68, 3);                        /* console */
	w32(b, o + 72, 0x100000);                 /* stack reserve */
	w32(b, o + 76, 0x1000);
	w32(b, o + 80, 0x100000);
	w32(b, o + 84, 0x1000);
	w32(b, o + 92, 16);                       /* data directories */
	uint32_t d = o + 96;                      /* the directory table */
	if (with_relocs) {
		w32(b, d + 5 * 8, 0x2000);        /* base relocations */
		w32(b, d + 5 * 8 + 4, 12);
	}
	/* .text: rva 0x1000, raw 0x200 */
	memcpy(b + 0x138, ".text\0\0\0", 8);
	w32(b, 0x138 + 8, 0x200);
	w32(b, 0x138 + 12, 0x1000);
	w32(b, 0x138 + 16, 0x200);
	w32(b, 0x138 + 20, 0x200);
	w32(b, 0x138 + 36, 0x60000020);           /* code, execute, read */
	/* .reloc: rva 0x2000, raw 0x400 */
	memcpy(b + 0x160, ".reloc\0\0", 8);
	w32(b, 0x160 + 8, 0x400);
	w32(b, 0x160 + 12, 0x2000);
	w32(b, 0x160 + 16, 0x200);
	w32(b, 0x160 + 20, 0x400);
	w32(b, 0x160 + 36, 0x42000040);           /* initialised data, read, discardable */
	/* the absolute address inside .text that a relocation has to fix up */
	w32(b, 0x200 + 0x10, 0x00400020);
	if (with_imports) {
		w32(b, d + 1 * 8, 0x2100);        /* the import directory */
		w32(b, d + 1 * 8 + 4, 40);
		/* one descriptor, then the null that ends the table */
		w32(b, 0x500, 0x2140);            /* OriginalFirstThunk */
		w32(b, 0x50C, 0x2180);            /* the library's name */
		w32(b, 0x510, 0x2160);            /* FirstThunk: the slots the loader writes */
		memcpy(b + 0x580, "kernel32.dll", 13);
		w32(b, 0x540, 0x21A0);            /* INT: name one */
		w32(b, 0x544, 0x21B0);            /* INT: name two */
		w32(b, 0x560, 0x21A0);            /* IAT: the same two, to be overwritten */
		w32(b, 0x564, 0x21B0);
		memcpy(b + 0x5A2, "One", 4);
		memcpy(b + 0x5B2, "Two", 4);
	}
	if (with_relocs) {
		w32(b, 0x400, 0x1000);            /* the page the entries are on */
		w32(b, 0x404, 12);                /* block size: header plus two entries */
		w16(b, 0x408, (uint16_t)((reloc_type << 12) | 0x10));
		w16(b, 0x40A, 0);                 /* ABSOLUTE padding */
	}
	*out_size = sz;
	return b;
}

/* A fresh space for one load attempt, so nothing carries over between checks. */
static bool fresh_space(struct vmm_space *s)
{
	return vmm_new_space(s) && vmm_clone_kernel_mapping(s);
}

int main(void)
{
	uint8_t *arena = aligned_alloc(4096, ARENA);
	struct mm_raw raw[] = {
		{ 0x0, 0x9F000, MEM_USABLE },
		{ 0x100000, 15 * MIB, MEM_USABLE },
		{ 0x200000, 0x30000, MEM_KERNEL },
	};
	struct memmap mm;
	CHECK(memmap_build(&mm, raw, 3));
	struct memmap lo = mm;
	size_t k = 0;
	for (size_t i = 0; i < lo.count; i++)
		if (lo.r[i].base < ARENA && lo.r[i].type == MEM_USABLE) {
			if (lo.r[i].base + lo.r[i].length > ARENA)
				lo.r[i].length = ARENA - lo.r[i].base;
			lo.r[k++] = lo.r[i];
		}
	lo.count = k;
	CHECK(pmm_init(&lo, (uintptr_t)arena));
	vmm_set_nx(true);
	struct kimage ki = { 0x200000, 0x210000, 0x210000, 0x218000, 0x218000, 0x230000 };
	struct vmm_space kern;
	uint64_t top = 0;
	CHECK(vmm_build_kernel_space(&kern, &mm, &ki, &top));
	vmm_set_kernel_space(&kern);

	/* ---------- the registry, as the kernel builds it ---------- */
	struct dll_registry reg;
	CHECK(dll_registry_init(&reg, dll_builtin, dll_builtin_count));

	/* ---------- the image ---------- */
	struct pe_image img;
	enum pe_err pe = pe_parse(&img, builtin_testdll, builtin_testdll_size);
	CHECK(pe == PE_OK);
	if (pe != PE_OK) {
		fprintf(stderr, "  %s\n", pe_err_str(pe));
		TEST_DONE();
	}
	CHECK(img.dll);
	CHECK(img.section_count == 3);
	CHECK(img.image_size == 0x4000);

	/* ---------- a successful load at a base that is not the preferred one ---------- */
	CHECK(fresh_space(&space));
	struct pe_loaded l;
	enum pe_load_err e = pe_load(&space, &img, LOAD_BASE, &reg, true, &l);
	CHECK(e == PE_LOAD_OK);
	if (e != PE_LOAD_OK) {
		fprintf(stderr, "  %s (%s)\n", pe_load_err_str(e), l.failed);
		TEST_DONE();
	}
	CHECK(l.base == LOAD_BASE);
	CHECK(l.relocations == 3);
	CHECK(l.imports == 1);
	CHECK(l.thunks == 1);
	CHECK(l.denied_imports == 0);
	CHECK(l.pages == 5);                       /* 0x4000 of image plus the thunk page */
	CHECK(l.thunk_va == LOAD_BASE + 0x4000);

	/*
	 * ---------- the loader's partial first page, against the file it came from ----------
	 *
	 * Every section of this image has a PointerToRawData that is not a multiple of the page size
	 * (0x400, 0x600, 0x800). That is what a real linker produces - the Firefox installer's
	 * sections are at 0x400, 0x12e00 and 0x16800 - and it is the only case that exercises the
	 * loader's partial-page copy. Loaded at the preferred base so nothing is relocated, every
	 * file-backed byte must equal the file's byte, except the import address table, which the
	 * loader fills with the thunks it generated.
	 */
	{
		struct vmm_space s2;
		CHECK(fresh_space(&s2));
		struct pe_loaded l2;
		CHECK(pe_load(&s2, &img, img.image_base, &reg, true, &l2) == PE_LOAD_OK);
		size_t compared = 0, wrong = 0;
		unsigned unaligned = 0;
		for (unsigned i = 0; i < img.section_count; i++) {
			const struct pe_section *sec = &img.sec[i];
			if (sec->raw_off % PAGE_SIZE != 0)
				unaligned++;
			for (size_t n = 0; n < sec->raw_size; n++) {
				uint32_t rva = sec->rva + (uint32_t)n;
				if (rva >= DLL_IAT_RVA && rva < DLL_IAT_RVA + 8 * l2.imports)
					continue;      /* the loader's thunk addresses belong here */
				uint8_t got = 0;
				CHECK(peek(&s2, img.image_base + rva, &got, 1));
				if (got != builtin_testdll[sec->raw_off + n])
					wrong++;
				compared++;
			}
		}
		CHECK(unaligned == img.section_count);
		CHECK(compared == builtin_testdll_size - img.headers_size - 8 * l2.imports);
		CHECK(wrong == 0);
		printf("  loader: %zu file bytes compared across %u sections with unaligned raw offsets,"
		       " %zu wrong\n", compared, unaligned, wrong);
	}

	/* access: .text executes, .rdata and the headers do not, .data writes and does not execute */
	uint64_t f = flags_of(&space, LOAD_BASE + 0x1000);
	CHECK((f & VM_NX) == 0);                   /* .text is executable */
	CHECK((f & VM_W) == 0);                    /* and not writable */
	CHECK((f & VM_U) != 0);
	f = flags_of(&space, LOAD_BASE + 0x2000);
	CHECK((f & VM_NX) != 0 && (f & VM_W) == 0);  /* .rdata: read only */
	f = flags_of(&space, LOAD_BASE + 0x3000);
	CHECK((f & VM_NX) != 0 && (f & VM_W) != 0);  /* .data: writable, not executable */
	f = flags_of(&space, LOAD_BASE + 0x4000);
	CHECK((f & VM_NX) == 0 && (f & VM_W) == 0);  /* thunks: executable, not writable */
	CHECK(!mapped(&space, LOAD_BASE + 0x5000));  /* nothing beyond the image */

	/* the code came across unchanged apart from its relocations */
	uint8_t code[8];
	CHECK(peek(&space, LOAD_BASE + 0x1000, code, 6));
	CHECK(code[0] == 0xB8 && code[5] == 0xC3);

	/* the 64-bit absolute pointer in .data was relocated to the load base */
	CHECK(peek64(&space, LOAD_BASE + DLL_DATA_PTR_RVA) == LOAD_BASE + DLL_DATA_VAL_RVA);
	/* and so was the absolute address the code reads through (mov rax, moffs64) */
	uint64_t moffs = 0;
	CHECK(peek(&space, LOAD_BASE + 0x1012, &moffs, 8));
	CHECK(moffs == LOAD_BASE + DLL_DATA_PTR_RVA);
	uint64_t iat_ref = 0;
	CHECK(peek(&space, LOAD_BASE + 0x1032, &iat_ref, 8));
	CHECK(iat_ref == LOAD_BASE + DLL_IAT_RVA);
	/* the value the relocated pointer leads to */
	uint32_t val = 0;
	CHECK(peek(&space, peek64(&space, LOAD_BASE + DLL_DATA_PTR_RVA), &val, 4));
	CHECK(val == 7);

	/* the import table holds a thunk, and the thunk is the synthesize form for cup-id */
	uint64_t thunk = peek64(&space, LOAD_BASE + DLL_IAT_RVA);
	CHECK(thunk == l.thunk_va);
	uint8_t t[25];
	CHECK(peek(&space, thunk, t, 25));
	CHECK(t[0] == 0x57);                        /* push rdi */
	CHECK(t[1] == 0x48 && t[2] == 0xB8);        /* mov rax, imm64 */
	uint64_t sel = 0;
	memcpy(&sel, t + 3, 8);
	CHECK(sel == ((1ULL << 62) | 6));           /* the synthesize selector, "cup-id" is 6 */
	CHECK(t[11] == 0x48 && t[12] == 0xBF);      /* mov rdi, imm64 */
	uint64_t name_va = 0;
	memcpy(&name_va, t + 13, 8);
	char prov[8];
	CHECK(peek(&space, name_va, prov, 6));
	CHECK(memcmp(prov, "cup-id", 6) == 0);
	CHECK(t[21] == 0x0F && t[22] == 0x05);      /* syscall */
	CHECK(t[23] == 0x5F && t[24] == 0xC3);      /* pop rdi; ret */

	/* exports resolve to addresses inside the mapping */
	CHECK(pe_loaded_export(&l, &img, "test_entry", 10) == LOAD_BASE + 0x1000);
	CHECK(pe_loaded_export(&l, &img, "test_read", 9) == LOAD_BASE + 0x1010);
	CHECK(pe_loaded_export(&l, &img, "test_call_import", 16) == LOAD_BASE + 0x1040);
	CHECK(pe_loaded_export(&l, &img, "nope", 4) == 0);

	/* unloading takes every page away again */
	pe_unload(&space, &l);
	CHECK(!mapped(&space, LOAD_BASE));
	CHECK(!mapped(&space, LOAD_BASE + 0x4000));

	/* ---------- the preferred base, with no relocation delta ---------- */
	CHECK(fresh_space(&space));
	e = pe_load(&space, &img, 0, &reg, true, &l);
	CHECK(e == PE_LOAD_OK);
	CHECK(l.base == img.image_base);
	CHECK(l.relocations == 3);                 /* still walked, just adding zero */
	CHECK(peek64(&space, l.base + DLL_DATA_PTR_RVA) == img.image_base + DLL_DATA_VAL_RVA);
	pe_unload(&space, &l);

	/* ---------- an unusable base ---------- */
	CHECK(fresh_space(&space));
	CHECK(pe_load(&space, &img, LOAD_BASE + 0x10, &reg, true, &l) == PE_LOAD_E_BASE);
	CHECK(pe_load(&space, &img, 0x1000, &reg, true, &l) == PE_LOAD_E_BASE);
	CHECK(pe_load(NULL, &img, LOAD_BASE, &reg, true, &l) == PE_LOAD_E_IMAGE);
	CHECK(pe_load(&space, NULL, LOAD_BASE, &reg, true, &l) == PE_LOAD_E_IMAGE);

	/* ---------- an import of a library this system does not have ---------- */
	uint8_t *b = dll_copy();
	memcpy(b + FO(DLL_DLLNAME_RVA), "shell32.dll\0", 12);
	struct pe_image img2;
	CHECK(pe_parse(&img2, b, builtin_testdll_size) == PE_OK);
	e = pe_load(&space, &img2, LOAD_BASE, &reg, true, &l);
	CHECK(e == PE_LOAD_E_IMPORT);
	CHECK(pe_load_win_error(e) == 126);
	CHECK(strcmp(l.failed, "shell32.dll!GetCurrentProcessId") == 0);
	CHECK(!mapped(&space, LOAD_BASE));         /* nothing left behind */
	free(b);

	/* ---------- an import of a function that library does not have ---------- */
	b = dll_copy();
	memcpy(b + FO(DLL_HINTNAME_RVA) + 2, "GetCurrentProcessIx", 19);
	CHECK(pe_parse(&img2, b, builtin_testdll_size) == PE_OK);
	e = pe_load(&space, &img2, LOAD_BASE, &reg, true, &l);
	CHECK(e == PE_LOAD_E_PROC);
	CHECK(pe_load_win_error(e) == 127);
	CHECK(strcmp(l.failed, "kernel32.dll!GetCurrentProcessIx") == 0);
	CHECK(!mapped(&space, LOAD_BASE));
	free(b);

	/* ---------- an image that cannot be moved because it has no relocations ---------- */
	b = dll_copy();
	w32(b, 0xC8 + 5 * 8, 0);                   /* clear the base-relocation directory */
	w32(b, 0xC8 + 5 * 8 + 4, 0);
	CHECK(pe_parse(&img2, b, builtin_testdll_size) == PE_OK);
	/* asked to load off its base it is refused, rather than quietly moved there: a caller
	 * that asked for one address and got another has been told nothing, and the failure that
	 * follows would land in the program instead of the loader */
	CHECK(pe_load(&space, &img2, LOAD_BASE, &reg, true, &l) == PE_LOAD_E_RELOC);
	CHECK(!mapped(&space, LOAD_BASE));
	CHECK(!mapped(&space, img2.image_base));
	/* asking for its own base is the load that works */
	CHECK(pe_load(&space, &img2, 0, &reg, true, &l) == PE_LOAD_OK);
	CHECK(l.base == img2.image_base);
	pe_unload(&space, &l);
	free(b);

	/* ---------- a PE32 image: the width of the field, and the types refused ---------- */
	size_t psz = 0;
	b = pe32_image(&psz, 3, true, false);      /* HIGHLOW */
	CHECK(b != NULL);
	CHECK(pe_parse(&img2, b, psz) == PE_OK);
	CHECK(img2.pe32);
	CHECK(pe_load(&space, &img2, LOAD_BASE, &reg, true, &l) == PE_LOAD_OK);
	CHECK(l.base == LOAD_BASE);
	CHECK(l.relocations == 1);
	{
		uint32_t v = 0;
		CHECK(peek(&space, LOAD_BASE + 0x1010, &v, 4));
		/* the 32-bit field holds the address it was linked with, plus the delta */
		CHECK(v == (uint32_t)(0x00400020u + (uint32_t)(LOAD_BASE - 0x400000u)));
	}
	pe_unload(&space, &l);
	free(b);

	/* a type this loader does not apply is refused and named, not skipped */
	b = pe32_image(&psz, 5, true, false);      /* 5 is not a type anything applies */
	CHECK(pe_parse(&img2, b, psz) == PE_OK);
	CHECK(pe_load(&space, &img2, LOAD_BASE, &reg, true, &l) == PE_LOAD_E_RELOC);
	CHECK(pe_load_last_reloc_type() == 5);
	CHECK(!mapped(&space, LOAD_BASE));
	free(b);

	/* DIR64 in a PE32 image is the other width's type: refused, and named */
	b = pe32_image(&psz, 10, true, false);
	CHECK(pe_parse(&img2, b, psz) == PE_OK);
	CHECK(pe_load(&space, &img2, LOAD_BASE, &reg, true, &l) == PE_LOAD_E_RELOC);
	CHECK(pe_load_last_reloc_type() == 10);
	free(b);

	/* a PE32 image with no relocation directory, asked to load off its base: refused */
	b = pe32_image(&psz, 3, false, false);
	CHECK(pe_parse(&img2, b, psz) == PE_OK);
	CHECK(pe_load(&space, &img2, LOAD_BASE, &reg, true, &l) == PE_LOAD_E_RELOC);
	CHECK(pe_load_last_reloc_type() == 0);
	free(b);

	/* ---------- a PE32 image's IAT: four-byte slots, and a thunk table read four at a time ---------- */
	pe_stub_hook = fake_stub;
	unsigned hooks_before = hook_calls;
	b = pe32_image(&psz, 3, true, true);
	CHECK(pe_parse(&img2, b, psz) == PE_OK);
	/* the thunk addresses would not fit a 32-bit slot above 4 GiB: refused, not truncated */
	CHECK(pe_load(&space, &img2, LOAD_BASE, &reg, true, &l) == PE_LOAD_E_THUNKS);
	CHECK(!mapped(&space, LOAD_BASE));
	/* below 4 GiB it loads, and both imports were seen: a four-byte stride, not eight */
	hooks_before = hook_calls;
	CHECK(pe_load(&space, &img2, 0x40100000ULL, &reg, true, &l) == PE_LOAD_OK);
	CHECK(l.imports == 2);
	CHECK(hook_calls == hooks_before + 2);
	{
		uint32_t s0 = 0, s1 = 0;
		CHECK(peek(&space, 0x40100000ULL + 0x2160, &s0, 4));
		CHECK(peek(&space, 0x40100000ULL + 0x2164, &s1, 4));
		/* the two slots hold the two thunks, four bytes apart: fake_stub's code is six bytes */
		CHECK(s0 == (uint32_t)l.thunk_va);
		CHECK(s1 == (uint32_t)l.thunk_va + 6);
	}
	pe_unload(&space, &l);
	pe_stub_hook = NULL;
	free(b);

	/* ---------- a section that wants to be writable and executable ---------- */
	b = dll_copy();
	w32(b, 0x148 + 36, 0xE0000020);            /* .text: code | execute | read | write */
	CHECK(pe_parse(&img2, b, builtin_testdll_size) == PE_OK);
	e = pe_load(&space, &img2, LOAD_BASE, &reg, true, &l);
	CHECK(e == PE_LOAD_E_WX);
	CHECK(pe_load_win_error(e) == 193);
	CHECK(!mapped(&space, LOAD_BASE));
	free(b);

	/* ---------- an import stub hook: its bytes become the thunk, the registry is not asked ---------- */
	CHECK(fresh_space(&space));
	pe_stub_hook = fake_stub;
	hook_calls = 0;
	CHECK(pe_parse(&img, builtin_testdll, builtin_testdll_size) == PE_OK);
	e = pe_load(&space, &img, LOAD_BASE, &reg, true, &l);
	pe_stub_hook = NULL;
	CHECK(e == PE_LOAD_OK);
	CHECK(hook_calls == 1 && l.imports == 1 && l.thunks == 1 && l.denied_imports == 0);
	uint8_t got[6] = { 0 };
	uint64_t iat = peek64(&space, LOAD_BASE + DLL_IAT_RVA);
	CHECK(iat == l.thunk_va);
	CHECK(peek(&space, iat, got, 6) && !memcmp(got, "\x57\x56\xB8\x34\x12\xC3", 6));
	pe_unload(&space, &l);
	/* a hook that declines (returns 0) leaves the registry in charge: same result as before */
	pe_stub_hook = decline_stub;
	CHECK(fresh_space(&space));
	e = pe_load(&space, &img, LOAD_BASE, &reg, true, &l);
	pe_stub_hook = NULL;
	CHECK(e == PE_LOAD_OK && l.imports == 1);
	pe_unload(&space, &l);

	TEST_DONE();
}
