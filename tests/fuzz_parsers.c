/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Malformed-input fuzzing for the three parsers that read untrusted bytes: PNG, BMP and PE.
 *
 * Deterministic (fixed seed, so a failure reproduces): every embedded sample is mutated many
 * ways - single bit flips, byte overwrites with boundary values, truncation, 32-bit field
 * smashes, chunk splices - and fed to the real decoder/reader under AddressSanitizer and
 * UBSan, which abort on any out-of-bounds access, overflow or undefined shift. The checks
 * here are only that a parser returns (with any verdict) and that a PE it accepts can be
 * walked through its exports without leaving the file.
 *
 * usage: fuzz_parsers [iterations-per-sample]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/image/image.h"
#include "../kernel/core/pe.h"
#include "harness.h"

extern const uint8_t builtin_img_logo_bmp[];   extern const size_t builtin_img_logo_bmp_size;
extern const uint8_t builtin_img_icon_bmp[];   extern const size_t builtin_img_icon_bmp_size;
extern const uint8_t builtin_img_top_bmp[];    extern const size_t builtin_img_top_bmp_size;
extern const uint8_t builtin_img_ember_png[];  extern const size_t builtin_img_ember_png_size;
extern const uint8_t builtin_img_rgb_png[];    extern const size_t builtin_img_rgb_png_size;
extern const uint8_t builtin_img_gray_png[];   extern const size_t builtin_img_gray_png_size;
extern const uint8_t builtin_img_wall_png[];   extern const size_t builtin_img_wall_png_size;
extern const uint8_t builtin_testdll[];        extern const size_t builtin_testdll_size;

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void)
{
	rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
	return (uint32_t)(rng >> 16);
}

static const uint32_t edge[] = { 0, 1, 2, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF,
	0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0xFFFFFFFEu, 0x40000000u, 0x01000000u };

static void mutate(uint8_t *b, size_t *len, size_t cap)
{
	unsigned kind = rnd() % 8;
	size_t n = *len;
	if (n == 0)
		return;
	switch (kind) {
	case 0: b[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8)); break;
	case 1: b[rnd() % n] = (uint8_t)rnd(); break;
	case 2: b[rnd() % n] = (uint8_t)edge[rnd() % (sizeof(edge) / sizeof(edge[0]))]; break;
	case 3: { /* smash a 32-bit field */
		if (n >= 4) {
			size_t o = rnd() % (n - 3);
			uint32_t v = edge[rnd() % (sizeof(edge) / sizeof(edge[0]))];
			memcpy(b + o, &v, 4);
		}
		break; }
	case 4: *len = rnd() % n; break;                       /* truncate */
	case 5: { /* a few random bytes */
		for (unsigned i = 0; i < 4; i++)
			b[rnd() % n] = (uint8_t)rnd();
		break; }
	case 6: { /* duplicate a block over another */
		size_t a = rnd() % n, d = rnd() % n, l = rnd() % 16;
		if (a + l <= n && d + l <= n)
			memmove(b + d, b + a, l);
		break; }
	default: { /* grow with junk, keeping the header intact */
		size_t add = rnd() % 32;
		if (n + add <= cap) {
			for (size_t i = 0; i < add; i++)
				b[n + i] = (uint8_t)rnd();
			*len = n + add;
		}
		break; }
	}
}

static uint32_t crc_table[256];
static void crc_init(void)
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i;
		for (int k = 0; k < 8; k++)
			c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
		crc_table[i] = c;
	}
}

/* Walk the PNG chunk list as far as it is sane and rewrite every chunk's CRC, so a mutation
 * inside IHDR or the compressed data reaches the code behind the CRC check instead of being
 * thrown out at the door. */
static void png_fix_crcs(uint8_t *b, size_t n)
{
	size_t o = 8;
	while (o + 12 <= n) {
		uint32_t len = ((uint32_t)b[o] << 24) | ((uint32_t)b[o + 1] << 16) |
			       ((uint32_t)b[o + 2] << 8) | b[o + 3];
		if ((size_t)len > n - o - 12)
			break;
		uint32_t c = 0xFFFFFFFFu;
		for (size_t i = 0; i < (size_t)len + 4; i++)
			c = crc_table[(c ^ b[o + 4 + i]) & 0xFF] ^ (c >> 8);
		c ^= 0xFFFFFFFFu;
		b[o + 8 + len] = (uint8_t)(c >> 24); b[o + 9 + len] = (uint8_t)(c >> 16);
		b[o + 10 + len] = (uint8_t)(c >> 8); b[o + 11 + len] = (uint8_t)c;
		o += 12 + (size_t)len;
	}
}

static uint32_t pool[512 * 512];

static void fuzz_image(const char *name, const uint8_t *src, size_t size, unsigned iters,
		       unsigned *accepted)
{
	size_t cap = size + 64;
	uint8_t *buf = malloc(cap);
	/* an exactly-sized heap copy, so ASan sees any read past the end of the data */
	for (unsigned it = 0; it < iters; it++) {
		memcpy(buf, src, size);
		size_t len = size;
		unsigned rounds = 1 + rnd() % 3;
		for (unsigned r = 0; r < rounds; r++)
			mutate(buf, &len, cap);
		if (len > 8 && buf[1] == 'P' && rnd() % 4 != 0)
			png_fix_crcs(buf, len);
		uint8_t *exact = malloc(len ? len : 1);
		memcpy(exact, buf, len);
		struct image img;
		/* a tight pool and a roomy one: both must be safe */
		size_t pools[2] = { 64, sizeof(pool) / sizeof(pool[0]) };
		for (int p = 0; p < 2; p++) {
			memset(&img, 0, sizeof(img));
			enum img_err e = img_decode(exact, len, &img, pool, pools[p]);
			if (e == IMG_OK) {
				(*accepted)++;
				CHECK(img.w > 0 && img.h > 0);
				CHECK((size_t)img.w * (size_t)img.h <= pools[p]);
			}
			(void)img_detect(exact, len);
		}
		free(exact);
	}
	free(buf);
	(void)name;
}

static void walk_pe(const struct pe_image *img)
{
	uint32_t n = pe_export_count(img);
	if (n > 4096)
		n = 4096;
	for (uint32_t o = 0; o < n + 2; o++) {
		uint32_t rva, fr, fl;
		(void)pe_export_by_ordinal(img, o, &rva, &fr, &fl);
	}
	size_t l = 0;
	const char *nm = pe_export_name(img, &l);
	if (nm)
		for (size_t i = 0; i < l; i++)
			(void)nm[i];
	uint32_t rva, fr, fl;
	(void)pe_export_find(img, "Add", 3, &rva, &fr, &fl);
	for (unsigned d = 0; d < 16; d++) {
		uint32_t sz;
		(void)pe_dir_off(img, (enum pe_dir)d, &sz);
	}
	for (uint32_t r = 0; r < img->image_size + 16 && r < 0x20000; r += 0x101)
		(void)pe_rva_to_off(img, r, 4);
	(void)pe_section_of(img, 0xFFFFFFFFu);
}

static void fuzz_pe(unsigned iters, unsigned *accepted)
{
	size_t cap = builtin_testdll_size + 64;
	uint8_t *buf = malloc(cap);
	for (unsigned it = 0; it < iters; it++) {
		memcpy(buf, builtin_testdll, builtin_testdll_size);
		size_t len = builtin_testdll_size;
		unsigned rounds = 1 + rnd() % 4;
		for (unsigned r = 0; r < rounds; r++)
			mutate(buf, &len, cap);
		uint8_t *exact = malloc(len ? len : 1);
		memcpy(exact, buf, len);
		struct pe_image img;
		memset(&img, 0, sizeof(img));
		if (pe_parse(&img, exact, len) == PE_OK) {
			(*accepted)++;
			walk_pe(&img);
		}
		free(exact);
	}
	free(buf);
}

int main(int argc, char **argv)
{
	unsigned iters = argc > 1 ? (unsigned)atoi(argv[1]) : 20000;
	if (argc > 2)
		rng ^= (uint64_t)strtoull(argv[2], NULL, 0) * 0x2545F4914F6CDD1Dull;
	struct { const char *n; const uint8_t *d; size_t s; } samples[] = {
		{ "logo.bmp", builtin_img_logo_bmp, builtin_img_logo_bmp_size },
		{ "icon.bmp", builtin_img_icon_bmp, builtin_img_icon_bmp_size },
		{ "top.bmp", builtin_img_top_bmp, builtin_img_top_bmp_size },
		{ "ember.png", builtin_img_ember_png, builtin_img_ember_png_size },
		{ "rgb.png", builtin_img_rgb_png, builtin_img_rgb_png_size },
		{ "gray.png", builtin_img_gray_png, builtin_img_gray_png_size },
		{ "wall.png", builtin_img_wall_png, builtin_img_wall_png_size },
	};
	crc_init();
	unsigned acc = 0;
	for (unsigned i = 0; i < sizeof(samples) / sizeof(samples[0]); i++)
		fuzz_image(samples[i].n, samples[i].d, samples[i].s, iters, &acc);
	unsigned pacc = 0;
	fuzz_pe(iters * 4, &pacc);
	printf("  fuzz: %u images x2 pools, %u PE mutants; %u image decodes and %u PE parses still accepted\n",
	       iters * 7, iters * 4, acc, pacc);
	TEST_DONE();
}
