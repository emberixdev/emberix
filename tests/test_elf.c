/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The ELF reader: a valid image must load, and every malformed image must be refused with
 * the reason it deserves rather than half-loaded. The last two tests are the ones that
 * matter most: truncation at every length and a byte-flip sweep over a valid file. Both
 * assert a property on whatever comes back, so a parse that says OK for a broken file fails.
 */
#include <stdlib.h>
#include <string.h>
#include <emberix/types.h>
#include "elf.h"
#include "harness.h"

#define IMG_SIZE  0x4000u
#define USER_BASE 0x0000000100000000ULL
#define USER_MAX  0x0000800000000000ULL
#define PHOFF     64u
#define PHENT     56u
#define PT_LOAD_  1u
#define PT_NOTE_  4u
#define PF_X_     1u
#define PF_W_     2u
#define PF_R_     4u

static uint8_t img[IMG_SIZE];

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

struct segspec {
	uint64_t vaddr, offset, filesz, memsz;
	uint32_t flags;
};

static void phdr(uint8_t *p, uint32_t type, uint32_t flags, uint64_t off, uint64_t vaddr,
		 uint64_t filesz, uint64_t memsz)
{
	wr32(p + 0, type);
	wr32(p + 4, flags);
	wr64(p + 8, off);
	wr64(p + 16, vaddr);
	wr64(p + 24, vaddr);            /* p_paddr */
	wr64(p + 32, filesz);
	wr64(p + 40, memsz);
	wr64(p + 48, 0x1000);           /* p_align */
}

/* A well-formed image: one phdr per segment, each segment's bytes where its offset says. */
static void build(const struct segspec *s, unsigned n, uint64_t entry)
{
	memset(img, 0, sizeof(img));
	img[0] = 0x7F;
	img[1] = 'E';
	img[2] = 'L';
	img[3] = 'F';
	img[4] = 2;                     /* ELFCLASS64 */
	img[5] = 1;                     /* little endian */
	img[6] = 1;                     /* EV_CURRENT */
	wr16(img + 16, 2);              /* ET_EXEC */
	wr16(img + 18, 62);             /* EM_X86_64 */
	wr32(img + 20, 1);
	wr64(img + 24, entry);
	wr64(img + 32, PHOFF);
	wr16(img + 52, 64);             /* e_ehsize */
	wr16(img + 54, PHENT);          /* e_phentsize */
	wr16(img + 56, (uint16_t)n);
	for (unsigned i = 0; i < n; i++) {
		phdr(img + PHOFF + i * PHENT, PT_LOAD_, s[i].flags, s[i].offset, s[i].vaddr,
		     s[i].filesz, s[i].memsz);
		for (uint64_t b = 0; b < s[i].filesz; b++)
			if (s[i].offset + b < sizeof(img))
				img[s[i].offset + b] = (uint8_t)(0x90 + i);   /* nop-ish filler */
	}
}

/* The two-segment shape every test starts from: text at USER_BASE, data a page later. */
static void build_two(void)
{
	const struct segspec s[2] = {
		{ USER_BASE,            0x1000, 0x100, 0x100, PF_R_ | PF_X_ },
		{ USER_BASE + 0x1000,   0x2000, 0x80,  0x200, PF_R_ | PF_W_ },
	};
	build(s, 2, USER_BASE + 0x10);
}

/* Whatever elf_parse calls OK must actually be loadable. */
static void check_invariants(const struct elf_image *im, size_t size)
{
	uint64_t last = 0;
	CHECK(im->segments > 0 && im->segments <= ELF_MAX_SEGMENTS);
	bool entry_ok = false;
	for (unsigned i = 0; i < im->segments; i++) {
		const struct elf_segment *s = &im->seg[i];
		CHECK(s->memsz > 0);
		CHECK(s->filesz <= s->memsz);
		CHECK(s->offset <= size && s->filesz <= size - s->offset);
		CHECK(s->vaddr < USER_MAX && s->memsz <= USER_MAX - s->vaddr);
		CHECK(!((s->flags & PF_W_) && (s->flags & PF_X_)));
		CHECK(s->vaddr >= last);
		if ((s->flags & PF_X_) && im->entry >= s->vaddr && im->entry < s->vaddr + s->memsz)
			entry_ok = true;
		last = s->vaddr + s->memsz;
	}
	CHECK(entry_ok);
	CHECK(im->end == last);
}

int main(void)
{
	struct elf_image im;
	unsigned errs = 0;

	/* ---- a valid image loads ---- */
	build_two();
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_OK);
	CHECK(im.segments == 2);
	CHECK(im.entry == USER_BASE + 0x10);
	CHECK(im.seg[0].vaddr == USER_BASE && im.seg[0].filesz == 0x100 && im.seg[0].memsz == 0x100);
	CHECK(im.seg[1].vaddr == USER_BASE + 0x1000 && im.seg[1].memsz == 0x200);
	CHECK(im.end == USER_BASE + 0x1200);
	check_invariants(&im, sizeof(img));

	/* ---- a single segment is enough ---- */
	const struct segspec one[1] = { { USER_BASE, 0x1000, 0x40, 0x40, PF_R_ | PF_X_ } };
	build(one, 1, USER_BASE);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_OK);
	CHECK(im.segments == 1);

	/* ---- header refusals ---- */
	CHECK(elf_parse(NULL, 100, &im) == ELF_E_SMALL);
	CHECK(elf_parse(img, 63, &im) == ELF_E_SMALL);

	build_two();
	for (int i = 0; i < 4; i++) {
		img[i] ^= 0xFF;
		CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_MAGIC);
		img[i] ^= 0xFF;
	}
	img[4] = 1;                     /* ELFCLASS32 */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_CLASS);
	img[4] = 2;
	img[5] = 2;                     /* big endian */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_ENDIAN);
	img[5] = 1;
	img[6] = 0;                     /* EV_NONE */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_HEADER);
	img[6] = 1;

	wr16(img + 16, 3);              /* ET_DYN: a shared object, not a program */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_TYPE);
	wr16(img + 16, 1);              /* ET_REL: an object file */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_TYPE);
	wr16(img + 16, 2);

	wr16(img + 18, 3);              /* EM_386 */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_MACHINE);
	wr16(img + 18, 62);

	wr16(img + 52, 52);             /* e_ehsize */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_HEADER);
	wr16(img + 52, 64);
	wr16(img + 54, 32);             /* e_phentsize */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_HEADER);
	wr16(img + 54, PHENT);

	wr16(img + 56, 0);              /* no program headers */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_SEGMENTS);
	wr16(img + 56, 33);             /* more than the reader accepts */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_SEGMENTS);
	wr16(img + 56, 2);

	wr64(img + 32, sizeof(img) + 8);   /* phdr table past the end of the file */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_RANGE);
	wr64(img + 32, sizeof(img) - 56);  /* table starts fine, second entry runs off */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_RANGE);
	wr64(img + 32, PHOFF);

	/* ---- nine PT_LOAD segments: one more than the loader holds ---- */
	{
		struct segspec many[9];
		for (int i = 0; i < 9; i++) {
			many[i].vaddr = USER_BASE + (uint64_t)i * 0x1000;
			many[i].offset = 0x1000;   /* shared file bytes are fine; only the addresses must not overlap */
			many[i].filesz = 0x10;
			many[i].memsz = 0x10;
			many[i].flags = PF_R_;
		}
		build(many, 9, USER_BASE);
		CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_SEGMENTS);
	}

	/* ---- segment refusals ---- */
	struct segspec s[2];
	s[0] = (struct segspec){ USER_BASE, 0x1000, 0x100, 0x100, PF_R_ | PF_X_ };
	s[1] = (struct segspec){ USER_BASE + 0x1000, 0x2000, 0x80, 0x200, PF_R_ | PF_W_ };

	s[0].filesz = 0x200;            /* more bytes than the segment has room for */
	build(s, 2, USER_BASE);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_RANGE);
	s[0].filesz = 0x100;
	s[0].memsz = 0;                 /* an empty segment */
	build(s, 2, USER_BASE);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_RANGE);
	s[0].memsz = 0x100;

	s[0].offset = sizeof(img) + 0x1000;
	build(s, 2, USER_BASE);         /* the filler loop skips out-of-file bytes */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_RANGE);
	s[0].offset = 0x3000;           /* inside the buffer, but the bytes run past the size */
	CHECK(elf_parse(img, IMG_SIZE - 1, &im) == ELF_E_RANGE);
	s[0].offset = 0x1000;

	s[1].vaddr = USER_MAX;          /* above user space */
	build(s, 2, USER_BASE);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_RANGE);
	s[1].vaddr = USER_MAX - 0x100;  /* starts below the limit, runs past it */
	s[1].memsz = 0x200;
	build(s, 2, USER_BASE);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_RANGE);
	s[1].vaddr = USER_BASE + 0x1000;
	s[1].memsz = 0x200;

	s[1].offset = 0x2100;           /* address and offset disagree about the page */
	build(s, 2, USER_BASE);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_ALIGN);
	s[1].offset = 0x2000;

	s[1].flags = PF_R_ | PF_W_ | PF_X_;   /* writable and executable */
	build(s, 2, USER_BASE);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_WX);
	s[1].flags = PF_R_ | PF_W_;

	s[1].vaddr = USER_BASE;         /* second segment starts inside the first */
	build(s, 2, USER_BASE);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_OVERLAP);
	s[1].vaddr = USER_BASE + 0x1000;

	/* ---- entry point ---- */
	build(s, 2, USER_BASE + 0x1000);     /* inside the read/write data segment only */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_ENTRY);
	build(s, 2, USER_BASE - 0x1000);     /* before every segment */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_ENTRY);
	build(s, 2, USER_BASE + 0x100);      /* one past the end of the text segment */
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_ENTRY);

	/* ---- non-PT_LOAD program headers are skipped ---- */
	build(s, 2, USER_BASE);
	phdr(img + PHOFF + 2 * PHENT, PT_NOTE_, 0, 0, 0, 0, 0);
	wr16(img + 56, 3);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_OK);
	CHECK(im.segments == 2);
	phdr(img + PHOFF + 0 * PHENT, PT_NOTE_, 0, 0, 0, 0, 0);
	phdr(img + PHOFF + 1 * PHENT, PT_NOTE_, 0, 0, 0, 0, 0);
	phdr(img + PHOFF + 2 * PHENT, PT_NOTE_, 0, 0, 0, 0, 0);
	CHECK(elf_parse(img, sizeof(img), &im) == ELF_E_SEGMENTS);

	/* ---- every error has a distinct, non-empty sentence ---- */
	for (int e = ELF_OK; e <= ELF_E_ENTRY; e++) {
		const char *str = elf_err_str((enum elf_err)e);
		CHECK(str && str[0]);
		for (int f = e + 1; f <= ELF_E_ENTRY; f++)
			CHECK(strcmp(str, elf_err_str((enum elf_err)f)) != 0);
	}
	CHECK_STR(elf_err_str(ELF_E_WX), "a segment is both writable and executable");
	(void)errs;

	/* ---- truncation: no length may produce a loadable image with a segment outside it ---- */
	build_two();
	for (size_t n = 0; n <= sizeof(img); n++) {
		enum elf_err e = elf_parse(img, n, &im);
		CHECK(e == ELF_OK || e == ELF_E_SMALL || e == ELF_E_RANGE);
		if (e == ELF_OK)
			check_invariants(&im, n);
	}

	/* ---- byte-flip sweep: a single corrupted byte may not yield an unloadable "OK" ---- */
	build_two();
	for (size_t i = 0; i < sizeof(img); i++) {
		img[i] ^= 0xFF;
		if (elf_parse(img, sizeof(img), &im) == ELF_OK)
			check_invariants(&im, sizeof(img));
		img[i] ^= 0xFF;
	}

	/* ---- deterministic multi-byte corruption ---- */
	uint32_t seed = 0x5eed1234u;
	for (int round = 0; round < 3000; round++) {
		seed = seed * 1664525u + 1013904223u;
		size_t at = (seed >> 8) % sizeof(img);
		uint8_t was = img[at];
		seed = seed * 1664525u + 1013904223u;
		img[at] = (uint8_t)(seed >> 16);
		if (elf_parse(img, sizeof(img), &im) == ELF_OK)
			check_invariants(&im, sizeof(img));
		img[at] = was;
	}

	TEST_DONE();
}
