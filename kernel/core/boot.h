/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BOOT_H
#define BOOT_H
#include <emberix/bootinfo.h>
#include "memmap.h"

enum firmware_type { FW_UNKNOWN = 0, FW_BIOS, FW_UEFI };

struct boot_state {
	enum firmware_type fw;
	char fw_vendor[64];
	uint32_t fw_revision;
	struct eb_framebuffer fb;
	bool fb_valid;
	uint64_t rsdp;             /* 0: search legacy areas */
	uint64_t smbios, smbios3;
	uint64_t tsc_loader;       /* 0 if unknown */
	uint64_t efi_system_table;
	uint32_t boot_drive;       /* BIOS only */
	struct mm_raw raw[MM_MAX_RAW];
	size_t raw_count;
	bool raw_truncated;
};

extern struct boot_state g_boot;
const char *firmware_name(enum firmware_type t);

/* Validates and converts either boot protocol. On failure returns false and sets *err. */
bool boot_parse(uint64_t arg, uint64_t magic, const char **err);
/* Marks a range reserved before boot_build_memmap (for example live firmware page tables). */
void boot_reserve(uint64_t base, uint64_t len);
/* Adds kernel, framebuffer and low-memory overlays, then normalizes. */
bool boot_build_memmap(struct memmap *out);

#endif
