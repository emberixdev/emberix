/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <kernel.h>
#include "acpi.h"
#include "harness.h"

/* Synthetic physical memory: phys address == offset into arena. */
#define ARENA 0x100000
static uint8_t mem[ARENA];

static const void *map(uint64_t phys, uint64_t len, void *ctx)
{
	(void)ctx;
	if (phys + len > ARENA || phys + len < phys)
		return NULL;
	return mem + phys;
}

static void fix_sum(uint8_t *t, size_t len, size_t csum_off)
{
	t[csum_off] = 0;
	t[csum_off] = (uint8_t)(0 - acpi_checksum(t, len));
}

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

static void sdt(uint8_t *t, const char *sig, uint32_t len)
{
	memset(t, 0, len);
	memcpy(t, sig, 4);
	put32(t + 4, len);
	t[8] = 1;
	memcpy(t + 10, "EMBRIX", 6);
}

/* Builds RSDP(v2) @0xE0010 -> XSDT @0x20000 -> MADT @0x30000 (+FACP @0x31000). */
static void build(int xsdt, int cpus)
{
	memset(mem, 0, sizeof mem);
	uint8_t *madt = mem + 0x30000;
	uint32_t mlen = 44 + (uint32_t)cpus * 8 + 12;
	sdt(madt, "APIC", mlen);
	put32(madt + 36, 0xFEE00000);
	put32(madt + 40, 1);                          /* PCAT_COMPAT */
	uint32_t off = 44;
	for (int i = 0; i < cpus; i++, off += 8) {
		madt[off] = 0; madt[off + 1] = 8;
		madt[off + 2] = (uint8_t)i; madt[off + 3] = (uint8_t)(i * 2);   /* apic id = 2*i */
		put32(madt + off + 4, i == cpus - 1 ? 2 : 1);   /* last one: online-capable only */
	}
	madt[off] = 1; madt[off + 1] = 12; madt[off + 2] = 7;               /* IOAPIC id 7 */
	put32(madt + off + 4, 0xFEC00000); put32(madt + off + 8, 0);
	fix_sum(madt, mlen, 9);

	uint8_t *fadt = mem + 0x31000;
	sdt(fadt, "FACP", 116);
	fix_sum(fadt, 116, 9);

	uint8_t *root = mem + 0x20000;
	size_t es = xsdt ? 8 : 4;
	sdt(root, xsdt ? "XSDT" : "RSDT", (uint32_t)(36 + 2 * es));
	if (xsdt) { put64(root + 36, 0x31000); put64(root + 44, 0x30000); }
	else      { put32(root + 36, 0x31000); put32(root + 40, 0x30000); }
	fix_sum(root, 36 + 2 * es, 9);

	uint8_t *r = mem + 0xE0010;
	memcpy(r, "RSD PTR ", 8);
	memcpy(r + 9, "EMBRIX", 6);
	r[15] = xsdt ? 2 : 0;
	put32(r + 16, 0x20000);
	put32(r + 20, 36);
	put64(r + 24, 0x20000);
	fix_sum(r, 20, 8);
	if (xsdt) fix_sum(r, 36, 32);
}

int main(void)
{
	struct acpi_info a;

	build(1, 4);
	CHECK(acpi_find_rsdp(map, NULL) == 0xE0010);
	CHECK(acpi_parse(&a, 0xE0010, map, NULL));
	CHECK(a.valid && a.using_xsdt && a.revision == 2);
	CHECK_STR(a.oem, "EMBRIX");
	CHECK(a.table_count == 2 && !memcmp(a.tables[0], "FACP", 4) && !memcmp(a.tables[1], "APIC", 4));
	CHECK(a.has_madt && a.pcat_compat && a.lapic_base == 0xFEE00000);
	CHECK(a.cpu_count == 4 && a.cpu_enabled == 3);
	CHECK(a.apic_id[0] == 0 && a.apic_id[3] == 6);
	CHECK(a.ioapic_count == 1 && a.ioapic[0].id == 7 && a.ioapic[0].addr == 0xFEC00000);

	build(0, 2);                                  /* ACPI 1.0: RSDT, 32-bit pointers */
	CHECK(acpi_parse(&a, 0xE0010, map, NULL));
	CHECK(a.valid && !a.using_xsdt && a.revision == 0 && a.cpu_count == 2);

	/* Corruption must be rejected, never crash. */
	build(1, 4);
	mem[0xE0010 + 8] ^= 0xFF;                     /* RSDP checksum */
	CHECK(!acpi_parse(&a, 0xE0010, map, NULL) && !a.valid && a.error);
	CHECK(acpi_find_rsdp(map, NULL) == 0);

	build(1, 4);
	mem[0x20000 + 4] = 0xFF; mem[0x20000 + 5] = 0xFF; mem[0x20000 + 7] = 0x7F;   /* absurd length */
	CHECK(!acpi_parse(&a, 0xE0010, map, NULL));

	build(1, 4);
	mem[0x30000 + 9] ^= 1;                        /* bad MADT checksum: table skipped, parse survives */
	CHECK(acpi_parse(&a, 0xE0010, map, NULL));
	CHECK(!a.has_madt && a.table_count == 1);

	build(1, 4);
	put64(mem + 0x20000 + 36, 0xFFFFFFFFFFFF0000ULL);   /* table pointer outside memory */
	fix_sum(mem + 0x20000, 52, 9);
	CHECK(acpi_parse(&a, 0xE0010, map, NULL) && a.table_count == 1);

	build(1, 4);
	mem[0x30000 + 44 + 1] = 0;                    /* MADT entry with length 0: must not loop forever */
	fix_sum(mem + 0x30000, 44 + 4 * 8 + 12, 9);
	CHECK(acpi_parse(&a, 0xE0010, map, NULL));

	CHECK(!acpi_parse(&a, 0, map, NULL) && a.error);
	CHECK(!acpi_parse(&a, 0xFFFFFFF0, map, NULL));

	/* Fuzz: flip random bytes anywhere in the tables; parser must stay in bounds (ASan checks). */
	uint64_t seed = 99;
	for (int round = 0; round < 20000; round++) {
		build(round & 1, 1 + round % 8);
		for (int k = 0; k < 4; k++) {
			seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
			uint32_t where = (uint32_t)((seed >> 33) % 0x1000);
			uint32_t base = ((seed >> 20) & 1) ? 0x30000 : ((seed >> 21) & 1) ? 0x20000 : 0xE0010;
			mem[base + where % (base == 0xE0010 ? 36 : 0x200)] ^= (uint8_t)(seed >> 40);
		}
		acpi_parse(&a, 0xE0010, map, NULL);
		acpi_find_rsdp(map, NULL);
	}
	CHECK(1);
	TEST_DONE();
}
