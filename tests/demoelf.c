/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The program embedded in the kernel image, parsed by the same reader the kernel uses.
 * A demo that does not load would only be found at boot, so this checks it here instead:
 * the file must parse as OK, and every segment must be in user space and obey W^X.
 */
#include <stdio.h>
#include <stdlib.h>
#include <emberix/types.h>
#include "elf.h"
#include "harness.h"

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: demoelf FILE\n");
		return 2;
	}
	FILE *f = fopen(argv[1], "rb");
	CHECK(f != NULL);
	if (!f)
		TEST_DONE();
	CHECK(fseek(f, 0, SEEK_END) == 0);
	long size = ftell(f);
	CHECK(size > 0);
	rewind(f);
	uint8_t *buf = malloc((size_t)size);
	CHECK(buf != NULL);
	CHECK(fread(buf, 1, (size_t)size, f) == (size_t)size);
	fclose(f);

	struct elf_image im;
	enum elf_err e = elf_parse(buf, (size_t)size, &im);
	if (e != ELF_OK)
		fprintf(stderr, "  elf_parse: %s\n", elf_err_str(e));
	CHECK(e == ELF_OK);
	printf("  %ld bytes, entry %#llx, %u segments, end %#llx\n", size,
	       (unsigned long long)im.entry, im.segments, (unsigned long long)im.end);
	CHECK(im.seg[0].flags & 1);                  /* the first segment is the code */
	CHECK(im.entry >= im.seg[0].vaddr && im.entry < im.seg[0].vaddr + im.seg[0].memsz);
	CHECK(im.segments >= 1 && im.segments <= ELF_MAX_SEGMENTS);
	unsigned exec = 0, writable = 0;
	for (unsigned i = 0; i < im.segments; i++) {
		printf("    seg %u: vaddr %#llx memsz %#llx filesz %#llx flags %#x\n", i,
		       (unsigned long long)im.seg[i].vaddr, (unsigned long long)im.seg[i].memsz,
		       (unsigned long long)im.seg[i].filesz, im.seg[i].flags);
		CHECK(im.seg[i].vaddr >= 0x8000000000ULL);   /* the Cup's user base */
		CHECK(!((im.seg[i].flags & 2) && (im.seg[i].flags & 1)));
		if (im.seg[i].flags & 1)
			exec++;
		if (im.seg[i].flags & 2)
			writable++;
	}
	CHECK(exec >= 1);
	free(buf);
	TEST_DONE();
}
