/* SPDX-License-Identifier: Apache-2.0 */
/* Feeds synthetic UEFI and BIOS boot data through boot_parse() + boot_build_memmap(). */
#include <string.h>
#include <kernel.h>
#include <emberix/bios_handoff.h>
#include <emberix/layout.h>
#include "boot.h"
#include "harness.h"

/* Stand-ins for the linker-script symbols: the "kernel image" is this buffer. */
char kimg[0x30000] __attribute__((aligned(4096)));
__asm__(".globl __kernel_start\n.set __kernel_start, kimg\n"
	".globl __kernel_end\n.set __kernel_end, kimg + 0x30000\n");

static uint64_t region_type_at(const struct memmap *mm, uint64_t addr)
{
	for (size_t i = 0; i < mm->count; i++)
		if (addr >= mm->r[i].base && addr < mm->r[i].base + mm->r[i].length)
			return mm->r[i].type;
	return MEM_NONE;
}

static void efi_desc(uint8_t *p, size_t idx, size_t dsize, uint32_t type, uint64_t start, uint64_t pages)
{
	struct eb_efi_mem_desc d = { .type = type, .phys_start = start, .pages = pages };
	memcpy(p + idx * dsize, &d, sizeof d);
}

int main(void)
{
	const char *err = NULL;
	static struct memmap mm;

	/* ---- UEFI ---- */
	static uint8_t map[48 * 6];
	const size_t dsize = 48;                       /* firmware descriptors are padded */
	memset(map, 0, sizeof map);
	efi_desc(map, 0, dsize, 7, 0x0, 0x9F);                   /* conventional below 640K */
	efi_desc(map, 1, dsize, 7, 0x100000, 0x7000);            /* conventional ~28 MiB */
	efi_desc(map, 2, dsize, 2, 0x7100000, 0x20);             /* loader data */
	efi_desc(map, 3, dsize, 6, 0x7120000, 0x10);             /* runtime data */
	efi_desc(map, 4, dsize, 9, 0x7130000, 0x8);              /* ACPI reclaim */
	efi_desc(map, 5, dsize, 11, 0xFEE00000, 1);              /* MMIO */

	static struct eb_bootinfo bi;
	memset(&bi, 0, sizeof bi);
	bi.version = EB_BOOTINFO_VERSION;
	bi.size = sizeof bi;
	bi.memmap_addr = (uint64_t)(uintptr_t)map;
	bi.memmap_size = sizeof map;
	bi.memmap_desc_size = dsize;
	bi.acpi_rsdp = 0xE0000;
	bi.tsc_loader_entry = 12345;
	bi.fb_valid = 1;
	bi.fb = (struct eb_framebuffer){ .base = 0xC0000000, .size = 1024 * 768 * 4, .width = 1024,
		.height = 768, .pitch = 4096, .bpp = 32, .red_pos = 16, .red_size = 8,
		.green_pos = 8, .green_size = 8, .blue_pos = 0, .blue_size = 8 };
	strcpy(bi.firmware_vendor, "EDK II");

	CHECK(boot_parse((uint64_t)(uintptr_t)&bi, EMBERIX_BOOT_MAGIC_UEFI, &err));
	CHECK(g_boot.fw == FW_UEFI && g_boot.rsdp == 0xE0000 && g_boot.fb_valid);
	CHECK_STR(g_boot.fw_vendor, "EDK II");
	CHECK(boot_build_memmap(&mm));
	CHECK(region_type_at(&mm, 0x1000) == MEM_RESERVED);              /* first MiB is overlaid */
	CHECK(region_type_at(&mm, 0x400000) == MEM_USABLE);
	CHECK(region_type_at(&mm, 0x7110000) == MEM_BOOTLOADER);
	CHECK(region_type_at(&mm, 0x7125000) == MEM_EFI_RUNTIME);
	CHECK(region_type_at(&mm, 0x7131000) == MEM_ACPI_RECLAIM);
	CHECK(region_type_at(&mm, 0xFEE00000) == MEM_RESERVED);
	CHECK(region_type_at(&mm, 0xC0000000) == MEM_FRAMEBUFFER);
	CHECK(region_type_at(&mm, (uint64_t)(uintptr_t)kimg) == MEM_KERNEL);

	/* Protocol mismatches are refused with a reason, not guessed at. */
	bi.version = 99;
	CHECK(!boot_parse((uint64_t)(uintptr_t)&bi, EMBERIX_BOOT_MAGIC_UEFI, &err) && err);
	bi.version = EB_BOOTINFO_VERSION;
	bi.memmap_desc_size = 8;
	CHECK(!boot_parse((uint64_t)(uintptr_t)&bi, EMBERIX_BOOT_MAGIC_UEFI, &err));
	CHECK(!boot_parse(0, EMBERIX_BOOT_MAGIC_UEFI, &err));
	CHECK(!boot_parse(1, 0xDEAD, &err));

	/* ---- BIOS ---- */
	static struct eb_bios_handoff h;
	memset(&h, 0, sizeof h);
	h.magic = BIOS_HANDOFF_MAGIC;
	h.boot_drive = 0x80;
	h.tsc_stage2 = 777;
	h.e820_count = 5;
	h.e820[0] = (struct eb_e820_entry){ 0, 0x9FC00, 1, 1 };
	h.e820[1] = (struct eb_e820_entry){ 0x9FC00, 0x400, 2, 1 };
	h.e820[2] = (struct eb_e820_entry){ 0x100000, 0x7EE0000, 1, 1 };
	h.e820[3] = (struct eb_e820_entry){ 0x7FE0000, 0x20000, 3, 1 };
	h.e820[4] = (struct eb_e820_entry){ 0x7000000, 0x1000, 1, 0 };   /* ext attr bit0 clear: ignored */
	h.vbe_ok = 1;
	h.vbe.bpp = 32; h.vbe.width = 1024; h.vbe.height = 768; h.vbe.pitch = 4096;
	h.vbe.phys_base = 0xFD000000;
	h.vbe.red_size = 8; h.vbe.red_pos = 16; h.vbe.green_size = 8; h.vbe.green_pos = 8;
	h.vbe.blue_size = 8; h.vbe.blue_pos = 0;

	CHECK(boot_parse((uint64_t)(uintptr_t)&h, EMBERIX_BOOT_MAGIC_BIOS, &err));
	CHECK(g_boot.fw == FW_BIOS && g_boot.rsdp == 0 && g_boot.boot_drive == 0x80);
	CHECK(g_boot.fb_valid && g_boot.fb.base == 0xFD000000 && g_boot.fb.size == 4096u * 768);
	CHECK(g_boot.raw_count == 4);
	CHECK(boot_build_memmap(&mm));
	CHECK(region_type_at(&mm, 0x7000000) == MEM_USABLE);             /* ignored entry did not reserve */
	CHECK(region_type_at(&mm, 0x7FE8000) == MEM_ACPI_RECLAIM);
	CHECK(region_type_at(&mm, 0xFD000000) == MEM_FRAMEBUFFER);

	h.e820_count = 0;
	CHECK(!boot_parse((uint64_t)(uintptr_t)&h, EMBERIX_BOOT_MAGIC_BIOS, &err) && err);
	h.e820_count = 5; h.magic = 0;
	CHECK(!boot_parse((uint64_t)(uintptr_t)&h, EMBERIX_BOOT_MAGIC_BIOS, &err));
	TEST_DONE();
}
