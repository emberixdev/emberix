/* SPDX-License-Identifier: Apache-2.0
 *
 * The demo's own pointers, checked against the rule the kernel applies to them.
 *
 * 0.4.4-m4 got through its first Spark call and then faulted: the program called put() with
 * 0x20d850, which is the kernel's rodata, because a register the program was still using had
 * been clobbered by the syscall. The kernel now preserves every register except the two result
 * words, and this suite checks the other half of that contract from the artifact's side: the
 * addresses the demo actually passes (its path, its output buffer, its strings, its stack) all
 * sit inside the ranges a Cup is given, the strings are not writable, and a kernel address is
 * refused. It also scans the program's data for any baked-in kernel pointer, which is what a
 * bad link would leave behind.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <emberix/types.h>
#include "elf.h"
#include "harness.h"
#include "../kernel/core/cup_mem.h"
#include "../kernel/core/cup.h"

#define KERNEL_LOW  0x200000ULL      /* the kernel image is linked here ... */
#define KERNEL_HIGH 0x400000ULL      /* ... and this is well past its end */

static uint8_t *find_bytes(const uint8_t *hay, size_t n, const char *needle, size_t m)
{
	if (m == 0 || n < m)
		return NULL;
	for (size_t i = 0; i + m <= n; i++)
		if (memcmp(hay + i, needle, m) == 0)
			return (uint8_t *)(hay + i);
	return NULL;
}

static uint64_t va_of(const struct elf_image *im, uint64_t off, const struct elf_segment **out)
{
	for (unsigned i = 0; i < im->segments; i++) {
		const struct elf_segment *s = &im->seg[i];
		if (off >= s->offset && off < s->offset + s->filesz) {
			*out = s;
			return s->vaddr + (off - s->offset);
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: demoptr FILE\n");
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
	CHECK(elf_parse(buf, (size_t)size, &im) == ELF_OK);
	CHECK(im.entry >= USER_BASE && im.end <= USER_STACK_TOP - PAGE_SIZE);

	/* The ranges the loader gives this Cup: one per segment, plus the stack page. */
	struct cup_range r[6];
	unsigned n = 0;
	for (unsigned i = 0; i < im.segments && n < 5; i++) {
		r[n].start = im.seg[i].vaddr & ~(PAGE_SIZE - 1);
		r[n].end = (im.seg[i].vaddr + im.seg[i].memsz + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
		r[n].flags = VM_P | VM_U | ((im.seg[i].flags & 2) ? VM_W : 0) |
			     ((im.seg[i].flags & 1) ? 0 : VM_NX);
		n++;
	}
	r[n].start = USER_STACK_TOP - PAGE_SIZE;
	r[n].end = USER_STACK_TOP;
	r[n].flags = VM_P | VM_U | VM_W | VM_NX;
	n++;

	/* 1. the path the demo passes to route.decide: a writable .data buffer, readable */
	static const char path_text[] = "C:\\Users\\Sam\\Documents\\Letter.txt";
	uint8_t *hit = find_bytes(buf, (size_t)size, path_text, sizeof(path_text) - 1);
	CHECK(hit != NULL);
	const struct elf_segment *seg = NULL;
	uint64_t path_va = hit ? va_of(&im, (uint64_t)(hit - buf), &seg) : 0;
	CHECK(path_va >= USER_BASE);
	CHECK(cup_range_allows(r, n, path_va, sizeof(path_text) - 1, false));   /* read */
	CHECK(cup_range_allows(r, n, path_va, sizeof(path_text) - 1, true));    /* write */

	/* 2. the output buffer route.decide writes into: inside .bss, writable */
	const struct elf_segment *bss = NULL;
	for (unsigned i = 0; i < im.segments; i++)
		if (im.seg[i].memsz > im.seg[i].filesz)
			bss = &im.seg[i];
	CHECK(bss != NULL);
	if (bss) {
		uint64_t bss_va = bss->vaddr + bss->filesz;
		CHECK(cup_range_allows(r, n, bss_va, 128, true));
		CHECK(bss_va >= USER_BASE);
	}

	/* 3. a string the demo prints: in .rodata, readable and NOT writable */
	hit = find_bytes(buf, (size_t)size, "route.decide ", 13);
	CHECK(hit != NULL);
	uint64_t str_va = hit ? va_of(&im, (uint64_t)(hit - buf), &seg) : 0;
	CHECK(str_va >= USER_BASE);
	CHECK(cup_range_allows(r, n, str_va, 13, false));
	CHECK(!cup_range_allows(r, n, str_va, 13, true));

	/* 4. the stack buffer put_hex formats into */
	CHECK(cup_range_allows(r, n, USER_STACK_TOP - 64, 18, true));
	CHECK(!cup_range_allows(r, n, USER_STACK_TOP, 1, false));

	/* 5. the address the 0.4.4-m4 fault carried: kernel rodata, refused */
	CHECK(!cup_range_allows(r, n, 0x20d850ULL, 1, false));
	CHECK(!cup_range_allows(r, n, KERNEL_LOW, 16, false));

	/* 6. nothing in the program's own data is a kernel address: a bad link would leave one */
	unsigned kernel_ptrs = 0;
	for (unsigned i = 0; i < im.segments; i++) {
		const struct elf_segment *s = &im.seg[i];
		if (s->flags & 1)
			continue;                       /* code, not data */
		for (uint64_t o = 0; o + 8 <= s->filesz; o += 8) {
			uint64_t w;
			memcpy(&w, buf + s->offset + o, 8);
			if (w >= KERNEL_LOW && w < KERNEL_HIGH)
				kernel_ptrs++;
		}
	}
	CHECK(kernel_ptrs == 0);
	printf("  %u ranges, path %#llx, bss %#llx, rodata %#llx\n", n,
	       (unsigned long long)path_va,
	       (unsigned long long)(bss ? bss->vaddr + bss->filesz : 0),
	       (unsigned long long)str_va);
	free(buf);
	TEST_DONE();
}
