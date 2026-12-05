/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Boot protocol, UEFI flavour.
 *
 * The UEFI loader fills one struct eb_bootinfo and calls the kernel entry
 * point with the System V ABI: %rdi = &bootinfo, %rsi = EMBERIX_BOOT_MAGIC_UEFI.
 * The BIOS path passes struct eb_bios_handoff instead (see bios_handoff.h).
 */
#ifndef EMBERIX_BOOTINFO_H
#define EMBERIX_BOOTINFO_H

#include <emberix/types.h>

#define EB_BOOTINFO_VERSION 1

struct eb_framebuffer {
	uint64_t base;      /* physical address */
	uint64_t size;      /* bytes */
	uint32_t width;
	uint32_t height;
	uint32_t pitch;     /* bytes per scanline */
	uint32_t bpp;       /* bits per pixel (only 32 is supported) */
	uint8_t  red_pos, red_size;
	uint8_t  green_pos, green_size;
	uint8_t  blue_pos, blue_size;
	uint8_t  reserved[2];
};

struct eb_bootinfo {
	uint32_t version;           /* EB_BOOTINFO_VERSION */
	uint32_t size;              /* sizeof(struct eb_bootinfo) */

	uint64_t tsc_loader_entry;  /* RDTSC at first loader instruction */

	/* Raw UEFI memory map, exactly as returned by GetMemoryMap. */
	uint64_t memmap_addr;
	uint64_t memmap_size;       /* bytes in use */
	uint64_t memmap_desc_size;
	uint32_t memmap_desc_version;
	uint32_t reserved0;

	uint64_t acpi_rsdp;         /* 0 if none */
	uint64_t smbios;            /* 0 if none */
	uint64_t smbios3;           /* 0 if none */
	uint64_t efi_system_table;
	uint64_t efi_runtime_services;

	uint64_t kernel_phys_start;
	uint64_t kernel_phys_end;

	uint32_t fb_valid;
	uint32_t firmware_revision;
	struct eb_framebuffer fb;

	char firmware_vendor[64];   /* ASCII, NUL terminated */
};

/* UEFI memory descriptor layout (EFI_MEMORY_DESCRIPTOR). */
struct eb_efi_mem_desc {
	uint32_t type;
	uint32_t pad;
	uint64_t phys_start;
	uint64_t virt_start;
	uint64_t pages;
	uint64_t attribute;
};

#endif
