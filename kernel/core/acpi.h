/* SPDX-License-Identifier: Apache-2.0 */
#ifndef ACPI_H
#define ACPI_H
#include <emberix/types.h>

#define ACPI_MAX_CPUS    256
#define ACPI_MAX_IOAPICS 16
#define ACPI_MAX_TABLES  64

struct acpi_ioapic {
	uint8_t id;
	uint32_t addr;
	uint32_t gsi_base;
};

struct acpi_info {
	bool valid;
	const char *error;          /* set when !valid */
	uint8_t revision;           /* RSDP revision: 0 = ACPI 1.0, >=2 = ACPI 2.0+ */
	char oem[7];
	bool using_xsdt;
	uint64_t rsdp_phys;
	uint32_t table_count;
	char tables[ACPI_MAX_TABLES][4];

	bool has_madt;
	bool pcat_compat;           /* legacy 8259 present */
	uint64_t lapic_base;
	uint32_t cpu_count;         /* enabled or online-capable processors */
	uint32_t cpu_enabled;
	uint32_t apic_id[ACPI_MAX_CPUS];
	uint32_t ioapic_count;
	struct acpi_ioapic ioapic[ACPI_MAX_IOAPICS];
};

/* Returns a pointer to len readable bytes at phys, or NULL if it cannot be mapped. */
typedef const void *(*acpi_map_fn)(uint64_t phys, uint64_t len, void *ctx);

uint8_t acpi_checksum(const void *p, size_t len);
/* Legacy BIOS search: EBDA then 0xE0000-0xFFFFF. Returns physical RSDP or 0. */
uint64_t acpi_find_rsdp(acpi_map_fn map, void *ctx);
bool acpi_parse(struct acpi_info *out, uint64_t rsdp_phys, acpi_map_fn map, void *ctx);

#endif
