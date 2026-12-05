/* SPDX-License-Identifier: Apache-2.0
 *
 * The GDT and the selectors the ring 3 entry uses.
 *
 * 0.4.2-m4 panicked with #GP(0x28) on the iretq in enter_user(): the frame carried selector
 * 0x28, which is index 5 with RPL 0. The descriptor there is DPL 3, but the CPU also requires
 * the new CS's RPL to equal the new CPL, so returning to ring 3 needs 0x2B and 0x23.
 *
 * This suite builds the same table from the same macros the kernel uses, decodes the
 * descriptors, and applies the architectural checks an iretq performs, so the frame
 * enter_user() builds is verified instead of assumed. It would have failed on 0.4.2-m4.
 */
#include <stdint.h>
#include "harness.h"
#include "gdt_desc.h"
#include <emberix/layout.h>

#define GDT_ENTRIES 8

static uint64_t table[GDT_ENTRIES];

static void build_table(void)
{
	table[0] = 0;
	table[1] = GDT_DESC_FLAT(GDT_ACCESS_KCODE,   GDT_FLAGS_LONG);
	table[2] = GDT_DESC_FLAT(GDT_ACCESS_KDATA,   GDT_FLAGS_PROT32);
	table[3] = GDT_DESC_FLAT(GDT_ACCESS_UCODE32, GDT_FLAGS_PROT32);
	table[4] = GDT_DESC_FLAT(GDT_ACCESS_UDATA,   GDT_FLAGS_PROT32);
	table[5] = GDT_DESC_FLAT(GDT_ACCESS_UCODE64, GDT_FLAGS_LONG);
	table[6] = GDT_DESC(0x0067, 0x123456, GDT_ACCESS_TSS, 0);   /* a TSS, base not flat */
	table[7] = 0x123456789ULL;                                  /* the TSS base, high half */
}

static unsigned index_of(uint16_t sel) { return (unsigned)(sel >> 3); }
static unsigned rpl_of(uint16_t sel) { return (unsigned)(sel & 3); }
static unsigned dpl_of(unsigned i) { return (unsigned)((table[i] >> 45) & 3); }
static int present(unsigned i) { return (int)((table[i] >> 47) & 1); }
static int is_code(unsigned i) { return (int)((table[i] >> 43) & 1); }
static int long_mode(unsigned i) { return (int)((table[i] >> 53) & 1); }
static int writable_data(unsigned i) { return is_code(i) == 0 && (int)((table[i] >> 41) & 1); }

/* What the CPU checks when an iretq returns to an outer privilege level. */
static int iretq_ok(uint16_t cs, uint16_t ss, unsigned new_cpl)
{
	if (index_of(cs) >= GDT_ENTRIES || !present(index_of(cs)))
		return 0;
	if (dpl_of(index_of(cs)) != new_cpl)          /* the code segment must be DPL == CPL */
		return 0;
	if (rpl_of(cs) != new_cpl)                    /* ...and the selector's RPL too */
		return 0;
	if (!is_code(index_of(cs)) || !long_mode(index_of(cs)))
		return 0;
	if (index_of(ss) >= GDT_ENTRIES || !present(index_of(ss)))
		return 0;
	if (dpl_of(index_of(ss)) != new_cpl || rpl_of(ss) != new_cpl)
		return 0;
	if (is_code(index_of(ss)) || !writable_data(index_of(ss)))
		return 0;
	return 1;
}

static void test_descriptors(void)
{
	build_table();
	CHECK(table[0] == 0);
	/* Pinned: these are the exact encodings the kernel shipped before the macros. */
	CHECK(table[1] == 0x00AF9A000000FFFFULL);
	CHECK(table[2] == 0x00CF92000000FFFFULL);
	CHECK(table[3] == 0x00CFFA000000FFFFULL);
	CHECK(table[4] == 0x00CFF2000000FFFFULL);
	CHECK(table[5] == 0x00AFFA000000FFFFULL);
	/* Flat: limit 0xFFFFF, base 0. */
	for (unsigned i = 1; i <= 5; i++) {
		CHECK((table[i] & 0xFFFF) == 0xFFFF);
		CHECK(((table[i] >> 48) & 0xF) == 0xF);
		CHECK(((table[i] >> 16) & 0xFFFFFF) == 0);
		CHECK(((table[i] >> 56) & 0xFF) == 0);
	}
	CHECK(dpl_of(1) == 0 && present(1) && is_code(1) && long_mode(1));
	CHECK(dpl_of(2) == 0 && present(2) && writable_data(2));
	CHECK(dpl_of(3) == 3 && present(3) && is_code(3) && !long_mode(3));
	CHECK(dpl_of(4) == 3 && present(4) && writable_data(4));
	CHECK(dpl_of(5) == 3 && present(5) && is_code(5) && long_mode(5));
	/* The TSS descriptor carries its base and limit. */
	CHECK(present(6));
	CHECK((table[6] & 0xFFFF) == 0x0067);
	CHECK(((table[6] >> 16) & 0xFFFFFF) == 0x123456);   /* base, low 24 bits */
	CHECK(((table[6] >> 56) & 0xFF) == 0);              /* base, high byte */
	CHECK(table[7] == 0x123456789ULL);
	/* A base with a high byte lands in bits 56..63. */
	uint64_t d = GDT_DESC(0x0067, 0xAB123456, GDT_ACCESS_TSS, 0);
	CHECK(((d >> 16) & 0xFFFFFF) == 0x123456);
	CHECK(((d >> 56) & 0xFF) == 0xAB);
}

static void test_selector_indices(void)
{
	CHECK(index_of(SEL_KERNEL_CS) == 1);
	CHECK(index_of(SEL_KERNEL_DS) == 2);
	CHECK(index_of(SEL_USER_CS32) == 3);
	CHECK(index_of(SEL_USER_DS) == 4);
	CHECK(index_of(SEL_USER_CS64) == 5);
	CHECK(index_of(SEL_TSS) == 6);
	CHECK(rpl_of(SEL_KERNEL_CS) == 0 && rpl_of(SEL_KERNEL_DS) == 0);
	CHECK(rpl_of(SEL_USER_CS64_3) == 3 && rpl_of(SEL_USER_DS3) == 3);
	CHECK(SEL_USER_CS64_3 == 0x2B);
	CHECK(SEL_USER_DS3 == 0x23);
}

static void test_ring3_frame(void)
{
	build_table();
	/* Exactly the frame enter_user() pushes, with the selectors it now uses. */
	CHECK(iretq_ok(SEL_USER_CS64_3, SEL_USER_DS3, 3));
	/* The 0.4.2-m4 frame: right descriptor, wrong RPL. This is the #GP(0x28). */
	CHECK(!iretq_ok(SEL_USER_CS64, SEL_USER_DS, 3));
	/* An RPL 3 selector on a DPL 0 code segment is refused too. */
	CHECK(!iretq_ok(SEL_KERNEL_CS | 3, SEL_USER_DS3, 3));
	/* The 32-bit compat code segment cannot be the target of a 64-bit iretq. */
	CHECK(!iretq_ok(SEL_USER_CS32 | 3, SEL_USER_DS3, 3));
}

static void test_sysret_agrees(void)
{
	build_table();
	/* STAR[63:48] = 0x18: SYSRET takes +16 for CS and +8 for SS, then ORs 3. */
	const uint64_t star_base = 0x18;
	uint16_t cs = (uint16_t)(((star_base + 16) & ~3ULL) | 3);
	uint16_t ss = (uint16_t)(((star_base + 8) & ~3ULL) | 3);
	CHECK(cs == SEL_USER_CS64_3);
	CHECK(ss == SEL_USER_DS3);
	CHECK(dpl_of(index_of(cs)) == 3 && long_mode(index_of(cs)));
	CHECK(dpl_of(index_of(ss)) == 3 && writable_data(index_of(ss)));
	/* SYSCALL: CS = STAR[47:32] = 0x08, SS = CS + 8 = 0x10. */
	CHECK(SEL_KERNEL_CS == 0x08);
	CHECK((uint16_t)(SEL_KERNEL_CS + 8) == SEL_KERNEL_DS);
	CHECK(dpl_of(index_of(SEL_KERNEL_CS)) == 0 && long_mode(index_of(SEL_KERNEL_CS)));
	CHECK(dpl_of(index_of(SEL_KERNEL_DS)) == 0 && writable_data(index_of(SEL_KERNEL_DS)));
}

int main(void)
{
	test_descriptors();
	test_selector_indices();
	test_ring3_frame();
	test_sysret_agrees();
	TEST_DONE();
}
