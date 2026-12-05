/* SPDX-License-Identifier: Apache-2.0 */
/* Boot-protocol front end: UEFI bootinfo or BIOS hand-off block -> struct boot_state. */
#include <kernel.h>
#include <emberix/layout.h>
#include <emberix/bios_handoff.h>
#include "boot.h"

struct boot_state g_boot;
extern char __kernel_start[], __kernel_end[];

const char *firmware_name(enum firmware_type t)
{
	return t == FW_UEFI ? "UEFI" : t == FW_BIOS ? "legacy BIOS" : "unknown";
}

static bool add_raw(uint64_t base, uint64_t len, uint32_t type)
{
	if (g_boot.raw_count >= MM_MAX_RAW) {
		g_boot.raw_truncated = true;
		return false;
	}
	g_boot.raw[g_boot.raw_count++] = (struct mm_raw){ base, len, type };
	return true;
}

static uint32_t efi_type_to_mem(uint32_t t)
{
	switch (t) {
	case 1: case 2:  return MEM_BOOTLOADER;      /* LoaderCode / LoaderData */
	case 3: case 4:  return MEM_USABLE;          /* BootServices Code/Data: free after exit */
	case 5: case 6:  return MEM_EFI_RUNTIME;
	case 7:          return MEM_USABLE;          /* Conventional */
	case 8:          return MEM_BAD;             /* Unusable */
	case 9:          return MEM_ACPI_RECLAIM;
	case 10:         return MEM_ACPI_NVS;
	default:         return MEM_RESERVED;        /* 0, MMIO, port space, PAL, persistent, ... */
	}
}

static uint32_t e820_type_to_mem(uint32_t t)
{
	switch (t) {
	case 1:  return MEM_USABLE;
	case 3:  return MEM_ACPI_RECLAIM;
	case 4:  return MEM_ACPI_NVS;
	case 5:  return MEM_BAD;
	default: return MEM_RESERVED;
	}
}

static bool parse_uefi(const struct eb_bootinfo *bi, const char **err)
{
	if (bi->version != EB_BOOTINFO_VERSION || bi->size < sizeof(*bi)) {
		*err = "bootinfo version/size mismatch (loader and kernel are out of sync)";
		return false;
	}
	if (!bi->memmap_addr || bi->memmap_desc_size < sizeof(struct eb_efi_mem_desc) ||
	    bi->memmap_desc_size > 4096 || bi->memmap_size == 0) {
		*err = "bootinfo has no usable UEFI memory map";
		return false;
	}
	g_boot.fw = FW_UEFI;
	memcpy(g_boot.fw_vendor, bi->firmware_vendor, sizeof(g_boot.fw_vendor));
	g_boot.fw_vendor[sizeof(g_boot.fw_vendor) - 1] = 0;
	g_boot.fw_revision = bi->firmware_revision;
	g_boot.rsdp = bi->acpi_rsdp;
	g_boot.smbios = bi->smbios;
	g_boot.smbios3 = bi->smbios3;
	g_boot.efi_system_table = bi->efi_system_table;
	g_boot.tsc_loader = bi->tsc_loader_entry;
	if (bi->fb_valid) {
		g_boot.fb = bi->fb;
		g_boot.fb_valid = true;
	}

	size_t count = bi->memmap_size / bi->memmap_desc_size;
	const uint8_t *p = (const uint8_t *)(uintptr_t)bi->memmap_addr;
	for (size_t i = 0; i < count; i++) {
		struct eb_efi_mem_desc d;
		memcpy(&d, p + i * bi->memmap_desc_size, sizeof(d));
		if (d.pages > (UINT64_MAX / PAGE_SIZE))
			continue;
		if (!add_raw(d.phys_start, d.pages * PAGE_SIZE, efi_type_to_mem(d.type)))
			break;
	}
	/* The bootinfo page and the map itself stay reserved until we are done reading them. */
	add_raw((uint64_t)(uintptr_t)bi, ALIGN_UP((uint64_t)bi->size, PAGE_SIZE), MEM_BOOTLOADER);
	add_raw(bi->memmap_addr, bi->memmap_size, MEM_BOOTLOADER);
	return true;
}

static bool parse_bios(const struct eb_bios_handoff *h, const char **err)
{
	if (h->magic != BIOS_HANDOFF_MAGIC) {
		*err = "BIOS hand-off block has a bad magic (stage 2 and kernel are out of sync)";
		return false;
	}
	if (h->e820_count == 0 || h->e820_count > BIOS_MAX_E820) {
		*err = "BIOS reported no E820 memory map (firmware too old)";
		return false;
	}
	g_boot.fw = FW_BIOS;
	memcpy(g_boot.fw_vendor, "legacy BIOS", 12);
	g_boot.boot_drive = h->boot_drive;
	g_boot.tsc_loader = h->tsc_stage2;
	g_boot.rsdp = 0;       /* found by scanning EBDA / BIOS area */

	for (uint32_t i = 0; i < h->e820_count; i++) {
		struct eb_e820_entry e = h->e820[i];
		if (e.ext_attr & 1)       /* bit 0 clear = "ignore this entry" */
			add_raw(e.base, e.length, e820_type_to_mem(e.type));
	}

	if (h->vbe_ok && h->vbe.bpp == 32 && h->vbe.phys_base) {
		struct eb_framebuffer *f = &g_boot.fb;
		f->base = h->vbe.phys_base;
		f->width = h->vbe.width;
		f->height = h->vbe.height;
		f->pitch = h->vbe.pitch;
		f->bpp = 32;
		f->size = (uint64_t)f->pitch * f->height;
		f->red_pos = h->vbe.red_pos;     f->red_size = h->vbe.red_size;
		f->green_pos = h->vbe.green_pos; f->green_size = h->vbe.green_size;
		f->blue_pos = h->vbe.blue_pos;   f->blue_size = h->vbe.blue_size;
		g_boot.fb_valid = true;
	}
	return true;
}

bool boot_parse(uint64_t arg, uint64_t magic, const char **err)
{
	memset(&g_boot, 0, sizeof(g_boot));
	if (!arg) {
		*err = "boot loader passed a null boot-information pointer";
		return false;
	}
	if (magic == EMBERIX_BOOT_MAGIC_UEFI)
		return parse_uefi((const struct eb_bootinfo *)(uintptr_t)arg, err);
	if (magic == EMBERIX_BOOT_MAGIC_BIOS)
		return parse_bios((const struct eb_bios_handoff *)(uintptr_t)arg, err);
	*err = "unknown boot magic: not started by an Emberix boot path";
	return false;
}

void boot_reserve(uint64_t base, uint64_t len)
{
	add_raw(base, len, MEM_RESERVED);
}

bool boot_build_memmap(struct memmap *out)
{
	uint64_t ks = (uint64_t)(uintptr_t)__kernel_start;
	uint64_t ke = (uint64_t)(uintptr_t)__kernel_end;
	add_raw(ks, ke - ks, MEM_KERNEL);
	/* The first MiB holds BIOS data, the hand-off block and (later) AP trampolines. */
	add_raw(0, 1 * MIB, MEM_RESERVED);
	if (g_boot.fb_valid)
		add_raw(g_boot.fb.base, g_boot.fb.size, MEM_FRAMEBUFFER);
	if (g_boot.raw_truncated)
		return false;
	return memmap_build(out, g_boot.raw, g_boot.raw_count);
}
