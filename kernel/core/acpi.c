/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Defensive ACPI table walker: RSDP -> (X|R)SDT -> MADT.
 * Every length is bounds-checked and every checksum verified; firmware tables
 * are untrusted input. Table memory is reached through a caller-supplied map
 * function so this file is unit-tested on the host.
 */
#include <kernel.h>
#include "acpi.h"

struct rsdp {
	char sig[8];
	uint8_t checksum;
	char oemid[6];
	uint8_t revision;
	uint32_t rsdt_addr;
	uint32_t length;
	uint64_t xsdt_addr;
	uint8_t ext_checksum;
	uint8_t reserved[3];
} __packed;

struct sdt_header {
	char sig[4];
	uint32_t length;
	uint8_t revision;
	uint8_t checksum;
	char oemid[6];
	char oem_table_id[8];
	uint32_t oem_revision;
	uint32_t creator_id;
	uint32_t creator_revision;
} __packed;

#define SDT_MAX_LEN (16u * 1024 * 1024)

uint8_t acpi_checksum(const void *p, size_t len)
{
	const uint8_t *b = p;
	uint8_t sum = 0;
	for (size_t i = 0; i < len; i++)
		sum = (uint8_t)(sum + b[i]);
	return sum;
}

static bool rsdp_ok(const struct rsdp *r)
{
	if (memcmp(r->sig, "RSD PTR ", 8) != 0)
		return false;
	if (acpi_checksum(r, 20) != 0)
		return false;
	if (r->revision >= 2) {
		/* The spec fixes the v2 structure at 36 bytes; anything else is corrupt. */
		if (r->length != sizeof(*r))
			return false;
		if (acpi_checksum(r, sizeof(*r)) != 0)
			return false;
	}
	return true;
}

static uint64_t scan_range(acpi_map_fn map, void *ctx, uint64_t start, uint64_t len)
{
	const uint8_t *p = map(start, len, ctx);
	if (!p)
		return 0;
	for (uint64_t off = 0; off + 20 <= len; off += 16) {
		if (memcmp(p + off, "RSD PTR ", 8) != 0)
			continue;
		struct rsdp r;
		uint64_t avail = len - off;
		memset(&r, 0, sizeof(r));
		memcpy(&r, p + off, avail < sizeof(r) ? avail : sizeof(r));
		if (r.revision >= 2 && avail < sizeof(r))
			continue;
		if (rsdp_ok(&r))
			return start + off;
	}
	return 0;
}

uint64_t acpi_find_rsdp(acpi_map_fn map, void *ctx)
{
	const uint16_t *ebda_seg = map(0x40E, 2, ctx);
	if (ebda_seg) {
		uint64_t ebda = (uint64_t)*ebda_seg << 4;
		if (ebda >= 0x80000 && ebda < 0xA0000) {
			uint64_t r = scan_range(map, ctx, ebda, 1024);
			if (r)
				return r;
		}
	}
	return scan_range(map, ctx, 0xE0000, 0x20000);
}

static const struct sdt_header *map_table(uint64_t phys, acpi_map_fn map, void *ctx, const char **err)
{
	const struct sdt_header *h = map(phys, sizeof(*h), ctx);
	if (!h) {
		*err = "table header is not mapped";
		return NULL;
	}
	struct sdt_header copy;
	memcpy(&copy, h, sizeof(copy));
	if (copy.length < sizeof(copy) || copy.length > SDT_MAX_LEN) {
		*err = "table length is out of range";
		return NULL;
	}
	h = map(phys, copy.length, ctx);
	if (!h) {
		*err = "table body is not mapped";
		return NULL;
	}
	if (acpi_checksum(h, copy.length) != 0) {
		*err = "table checksum mismatch";
		return NULL;
	}
	return h;
}

static void parse_madt(struct acpi_info *out, const uint8_t *t, uint32_t len)
{
	if (len < sizeof(struct sdt_header) + 8)
		return;
	uint32_t lapic32;
	uint32_t flags;
	memcpy(&lapic32, t + 36, 4);
	memcpy(&flags, t + 40, 4);
	out->has_madt = true;
	out->lapic_base = lapic32;
	out->pcat_compat = flags & 1;

	uint32_t off = 44;
	while (off + 2 <= len) {
		uint8_t type = t[off], elen = t[off + 1];
		if (elen < 2 || off + elen > len)
			break;                       /* malformed: stop, keep what we have */
		const uint8_t *e = t + off;
		if (type == 0 && elen >= 8) {                       /* Processor Local APIC */
			uint32_t fl;
			memcpy(&fl, e + 4, 4);
			if ((fl & 3) && out->cpu_count < ACPI_MAX_CPUS) {   /* enabled | online-capable */
				out->apic_id[out->cpu_count++] = e[3];
				if (fl & 1)
					out->cpu_enabled++;
			}
		} else if (type == 9 && elen >= 16) {               /* Processor Local x2APIC */
			uint32_t id, fl;
			memcpy(&id, e + 4, 4);
			memcpy(&fl, e + 8, 4);
			if ((fl & 3) && out->cpu_count < ACPI_MAX_CPUS) {
				out->apic_id[out->cpu_count++] = id;
				if (fl & 1)
					out->cpu_enabled++;
			}
		} else if (type == 1 && elen >= 12) {               /* I/O APIC */
			if (out->ioapic_count < ACPI_MAX_IOAPICS) {
				struct acpi_ioapic *io = &out->ioapic[out->ioapic_count++];
				io->id = e[2];
				memcpy(&io->addr, e + 4, 4);
				memcpy(&io->gsi_base, e + 8, 4);
			}
		} else if (type == 5 && elen >= 12) {               /* Local APIC address override */
			memcpy(&out->lapic_base, e + 4, 8);
		}
		off += elen;
	}
}

bool acpi_parse(struct acpi_info *out, uint64_t rsdp_phys, acpi_map_fn map, void *ctx)
{
	memset(out, 0, sizeof(*out));
	out->rsdp_phys = rsdp_phys;

	if (!rsdp_phys) {
		out->error = "no RSDP found";
		return false;
	}
	const struct rsdp *rp = map(rsdp_phys, 20, ctx);
	if (!rp) {
		out->error = "RSDP is not mapped";
		return false;
	}
	struct rsdp r;
	memset(&r, 0, sizeof(r));
	memcpy(&r, rp, 20);
	if (r.revision >= 2) {
		rp = map(rsdp_phys, sizeof(r), ctx);
		if (!rp) {
			out->error = "RSDP v2 is not mapped";
			return false;
		}
		memcpy(&r, rp, sizeof(r));
	}
	if (!rsdp_ok(&r)) {
		out->error = "RSDP signature or checksum invalid";
		return false;
	}
	out->revision = r.revision;
	memcpy(out->oem, r.oemid, 6);
	out->oem[6] = 0;

	uint64_t root_phys;
	size_t entry_size;
	if (r.revision >= 2 && r.xsdt_addr) {
		root_phys = r.xsdt_addr;
		entry_size = 8;
		out->using_xsdt = true;
	} else {
		root_phys = r.rsdt_addr;
		entry_size = 4;
	}

	const char *err = NULL;
	const struct sdt_header *root = map_table(root_phys, map, ctx, &err);
	if (!root) {
		out->error = err;
		return false;
	}
	uint32_t rlen = root->length;
	if (memcmp(root->sig, out->using_xsdt ? "XSDT" : "RSDT", 4) != 0) {
		out->error = "root table has the wrong signature";
		return false;
	}
	size_t entries = (rlen - sizeof(struct sdt_header)) / entry_size;
	const uint8_t *rb = (const uint8_t *)root + sizeof(struct sdt_header);

	for (size_t i = 0; i < entries; i++) {
		uint64_t tp = 0;
		memcpy(&tp, rb + i * entry_size, entry_size);
		const struct sdt_header *t = map_table(tp, map, ctx, &err);
		if (!t)
			continue;              /* skip bad tables, keep going */
		if (out->table_count < ACPI_MAX_TABLES)
			memcpy(out->tables[out->table_count++], t->sig, 4);
		if (memcmp(t->sig, "APIC", 4) == 0 && !out->has_madt)
			parse_madt(out, (const uint8_t *)t, t->length);
	}
	out->valid = true;
	return true;
}
