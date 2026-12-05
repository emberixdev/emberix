/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Emberix UEFI loader (BOOTX64.EFI).
 *
 * 1. Reads \EFI\EMBERIX\KERNEL.ELF from the volume it was started from.
 * 2. Validates it and places every PT_LOAD at its physical address.
 * 3. Picks a framebuffer, finds ACPI/SMBIOS, snapshots the memory map.
 * 4. ExitBootServices, then jumps to the kernel with (%rdi=bootinfo, %rsi=magic).
 *
 * The kernel pages are allocated as EfiLoaderCode: current EDK2 marks
 * EfiLoaderData non-executable, which would fault on the first kernel instruction.
 */
#include "efi.h"
#include "elf.h"
#include <emberix/bootinfo.h>
#include <emberix/layout.h>

#define KERNEL_PATH u"\\EFI\\EMBERIX\\KERNEL.ELF"
#define PAGE 4096ULL
#define KERNEL_MAX_BYTES (64ULL * 1024 * 1024)
#define PHYS_MIN 0x100000ULL
#define PHYS_MAX 0x40000000ULL    /* kernel must live below 1 GiB */

/* ---- freestanding primitives (no libc; rep movsb avoids gcc loop-idiom recursion) ---- */
void *memcpy(void *d, const void *s, size_t n)
{
	void *r = d;
	__asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
	return r;
}
void *memset(void *d, int c, size_t n)
{
	void *r = d;
	__asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
	return r;
}

static efi_system_table_t *ST;
static efi_boot_services_t *BS;

static void say16(const char16_t_ *s) { ST->con_out->output_string(ST->con_out, s); }

static void say(const char *s)
{
	char16_t_ buf[96];
	size_t n = 0;
	for (;; s++) {
		if (*s == '\n')
			buf[n++] = '\r';
		buf[n++] = (unsigned char)*s;
		if (!*s || n >= 92) {
			buf[n] = 0;
			say16(buf);
			if (!*s)
				return;
			n = 0;
		}
	}
}

static void say_hex(uint64_t v)
{
	char s[19] = "0x";
	for (int i = 0; i < 16; i++)
		s[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 0xF];
	s[18] = 0;
	say(s);
}

static efi_status_t fail(const char *what, efi_status_t st)
{
	ST->con_out->set_attribute(ST->con_out, 0x0C);   /* light red */
	say("\nEmberix loader error: ");
	say(what);
	if (st) {
		say(" (UEFI status ");
		say_hex(st);
		say(")");
	}
	say("\nPress the power button or reset to try again.\n");
	ST->con_out->set_attribute(ST->con_out, 0x07);
	BS->stall(10 * 1000 * 1000);
	return st ? st : EFI_LOAD_ERROR;
}

static int guid_eq(const efi_guid_t *a, const efi_guid_t *b)
{
	const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
	for (size_t i = 0; i < sizeof(*a); i++)
		if (x[i] != y[i])
			return 0;
	return 1;
}

static uint64_t rdtsc_now(void)
{
	uint32_t lo, hi;
	__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
	return ((uint64_t)hi << 32) | lo;
}

/* ---- kernel file ---- */
static efi_status_t read_kernel(efi_handle_t image, uint8_t **buf, uint64_t *size)
{
	static const efi_guid_t li_guid = EFI_GUID_LOADED_IMAGE, sfs_guid = EFI_GUID_SFS,
				fi_guid = EFI_GUID_FILE_INFO;
	efi_loaded_image_t *li;
	efi_sfs_t *fs;
	efi_file_t *root, *f;
	efi_status_t st;

	if (EFI_ERROR(st = BS->handle_protocol(image, &li_guid, (void **)&li)))
		return fail("cannot query the loaded image", st);
	if (EFI_ERROR(st = BS->handle_protocol(li->device_handle, &sfs_guid, (void **)&fs)))
		return fail("the boot volume has no readable file system", st);
	if (EFI_ERROR(st = fs->open_volume(fs, &root)))
		return fail("cannot open the boot volume", st);
	if (EFI_ERROR(st = root->open(root, &f, KERNEL_PATH, EFI_FILE_MODE_READ, 0)))
		return fail("kernel not found at \\EFI\\EMBERIX\\KERNEL.ELF", st);

	uint64_t infobuf[64];   /* 512 bytes, 8-aligned */
	efi_uintn_t isz = sizeof(infobuf);
	if (EFI_ERROR(st = f->get_info(f, &fi_guid, &isz, infobuf)))
		return fail("cannot stat the kernel file", st);
	uint64_t fsize = ((efi_file_info_t *)infobuf)->file_size;
	if (fsize < sizeof(elf64_ehdr_t) || fsize > KERNEL_MAX_BYTES)
		return fail("kernel file has an implausible size", 0);

	if (EFI_ERROR(st = BS->allocate_pool(EfiLoaderData, fsize, (void **)buf)))
		return fail("out of memory reading the kernel", st);
	efi_uintn_t got = fsize;
	if (EFI_ERROR(st = f->read(f, &got, *buf)) || got != fsize)
		return fail("short read on the kernel file", st);
	f->close(f);
	root->close(root);
	*size = fsize;
	return EFI_SUCCESS;
}

/* ---- ELF placement ---- */
static efi_status_t load_elf(const uint8_t *img, uint64_t fsize, uint64_t *entry,
			     uint64_t *lo_out, uint64_t *hi_out)
{
	elf64_ehdr_t eh;
	memcpy(&eh, img, sizeof(eh));
	if (eh.e_ident[0] != 0x7F || eh.e_ident[1] != 'E' || eh.e_ident[2] != 'L' || eh.e_ident[3] != 'F' ||
	    eh.e_ident[4] != 2 || eh.e_ident[5] != 1)
		return fail("kernel is not a little-endian ELF64 file", 0);
	if (eh.e_type != ET_EXEC || eh.e_machine != EM_X86_64)
		return fail("kernel is not an x86-64 executable", 0);
	if (eh.e_phentsize != sizeof(elf64_phdr_t) || eh.e_phnum == 0 || eh.e_phnum > 16 ||
	    eh.e_phoff > fsize || (uint64_t)eh.e_phnum * eh.e_phentsize > fsize - eh.e_phoff)
		return fail("kernel program headers are malformed", 0);

	uint64_t lo = UINT64_MAX, hi = 0;
	for (unsigned i = 0; i < eh.e_phnum; i++) {
		elf64_phdr_t ph;
		memcpy(&ph, img + eh.e_phoff + i * sizeof(ph), sizeof(ph));
		if (ph.p_type != PT_LOAD)
			continue;
		if (ph.p_filesz > ph.p_memsz || ph.p_offset > fsize || ph.p_filesz > fsize - ph.p_offset)
			return fail("kernel segment extends past the end of the file", 0);
		if (ph.p_paddr < PHYS_MIN || ph.p_memsz > PHYS_MAX || ph.p_paddr > PHYS_MAX - ph.p_memsz)
			return fail("kernel segment is outside the allowed physical range", 0);
		if (ph.p_paddr < lo)
			lo = ph.p_paddr;
		if (ph.p_paddr + ph.p_memsz > hi)
			hi = ph.p_paddr + ph.p_memsz;
	}
	if (lo >= hi)
		return fail("kernel has no loadable segments", 0);
	lo &= ~(PAGE - 1);
	hi = (hi + PAGE - 1) & ~(PAGE - 1);
	if (eh.e_entry < lo || eh.e_entry >= hi)
		return fail("kernel entry point is outside its image", 0);

	uint64_t addr = lo;
	efi_status_t st = BS->allocate_pages(AllocateAddress, EfiLoaderCode, (hi - lo) / PAGE, &addr);
	if (EFI_ERROR(st)) {
		say("Cannot reserve kernel memory at ");
		say_hex(lo);
		say("\n");
		return fail("firmware already uses the kernel's load address", st);
	}
	memset((void *)(uintptr_t)lo, 0, hi - lo);
	for (unsigned i = 0; i < eh.e_phnum; i++) {
		elf64_phdr_t ph;
		memcpy(&ph, img + eh.e_phoff + i * sizeof(ph), sizeof(ph));
		if (ph.p_type == PT_LOAD)
			memcpy((void *)(uintptr_t)ph.p_paddr, img + ph.p_offset, ph.p_filesz);
	}
	*entry = eh.e_entry;
	*lo_out = lo;
	*hi_out = hi;
	return EFI_SUCCESS;
}

/* ---- framebuffer ---- */
static unsigned ctz32(uint32_t v) { unsigned n = 0; while (v && !(v & 1)) { v >>= 1; n++; } return n; }
static unsigned pop32(uint32_t v) { unsigned n = 0; while (v) { n += v & 1; v >>= 1; } return n; }

static int fb_from_mode(struct eb_framebuffer *out, const efi_gop_mode_info_t *mi, const efi_gop_mode_t *m)
{
	if (mi->pixel_format == 0) {          /* RGBR */
		out->red_pos = 0; out->green_pos = 8; out->blue_pos = 16;
		out->red_size = out->green_size = out->blue_size = 8;
	} else if (mi->pixel_format == 1) {   /* BGRR */
		out->blue_pos = 0; out->green_pos = 8; out->red_pos = 16;
		out->red_size = out->green_size = out->blue_size = 8;
	} else if (mi->pixel_format == 2) {   /* explicit masks */
		out->red_pos = ctz32(mi->mask.red);     out->red_size = pop32(mi->mask.red);
		out->green_pos = ctz32(mi->mask.green); out->green_size = pop32(mi->mask.green);
		out->blue_pos = ctz32(mi->mask.blue);   out->blue_size = pop32(mi->mask.blue);
	} else {
		return 0;                          /* blt-only: no linear framebuffer */
	}
	out->base = m->fb_base;
	out->size = m->fb_size;
	out->width = mi->horizontal;
	out->height = mi->vertical;
	out->pitch = mi->pixels_per_scan_line * 4;
	out->bpp = 32;
	return 1;
}

static void setup_framebuffer(struct eb_bootinfo *bi)
{
	static const efi_guid_t gop_guid = EFI_GUID_GOP;
	efi_gop_t *gop;
	if (EFI_ERROR(BS->locate_protocol(&gop_guid, NULL, (void **)&gop)) || !gop->mode)
		return;
	/* Keep the firmware's current mode (usually the panel's native one). */
	if (gop->mode->info && fb_from_mode(&bi->fb, gop->mode->info, gop->mode)) {
		bi->fb_valid = 1;
		return;
	}
	/* Otherwise look for any linear 32-bit mode. */
	for (uint32_t i = 0; i < gop->mode->max_mode; i++) {
		efi_gop_mode_info_t *mi;
		efi_uintn_t sz;
		if (EFI_ERROR(gop->query_mode(gop, i, &sz, &mi)) || mi->pixel_format > 2)
			continue;
		if (EFI_ERROR(gop->set_mode(gop, i)))
			continue;
		if (fb_from_mode(&bi->fb, gop->mode->info, gop->mode)) {
			bi->fb_valid = 1;
			return;
		}
	}
}

static void find_tables(struct eb_bootinfo *bi)
{
	static const efi_guid_t acpi20 = EFI_GUID_ACPI20, acpi10 = EFI_GUID_ACPI10,
				smbios = EFI_GUID_SMBIOS, smbios3 = EFI_GUID_SMBIOS3;
	for (efi_uintn_t i = 0; i < ST->number_of_table_entries; i++) {
		const efi_config_table_t *t = &ST->configuration_table[i];
		uint64_t p = (uint64_t)(uintptr_t)t->table;
		if (guid_eq(&t->guid, &acpi20))
			bi->acpi_rsdp = p;                       /* ACPI 2.0 wins over 1.0 */
		else if (guid_eq(&t->guid, &acpi10) && !bi->acpi_rsdp)
			bi->acpi_rsdp = p;
		else if (guid_eq(&t->guid, &smbios))
			bi->smbios = p;
		else if (guid_eq(&t->guid, &smbios3))
			bi->smbios3 = p;
	}
}

typedef void (__attribute__((sysv_abi)) *kernel_entry_t)(struct eb_bootinfo *, uint64_t);

efi_status_t EFIAPI efi_main(efi_handle_t image, efi_system_table_t *st)
{
	uint64_t tsc0 = rdtsc_now();
	ST = st;
	BS = st->boot_services;

	BS->set_watchdog_timer(0, 0, 0, NULL);
	ST->con_out->clear_screen(ST->con_out);
	ST->con_out->set_attribute(ST->con_out, 0x0E);
	say("Emberix UEFI loader\n");
	ST->con_out->set_attribute(ST->con_out, 0x07);

	uint8_t *file = NULL;
	uint64_t fsize = 0, entry = 0, klo = 0, khi = 0;
	efi_status_t s;
	if (EFI_ERROR(s = read_kernel(image, &file, &fsize)))
		return s;
	say("Kernel read: ");
	say_hex(fsize);
	say(" bytes\n");
	if (EFI_ERROR(s = load_elf(file, fsize, &entry, &klo, &khi)))
		return s;
	BS->free_pool(file);
	say("Kernel placed at ");
	say_hex(klo);
	say(", entry ");
	say_hex(entry);
	say("\n");

	uint64_t bi_addr = 0;
	if (EFI_ERROR(s = BS->allocate_pages(AllocateAnyPages, EfiLoaderData, 1, &bi_addr)))
		return fail("cannot allocate the boot information page", s);
	struct eb_bootinfo *bi = (struct eb_bootinfo *)(uintptr_t)bi_addr;
	memset(bi, 0, PAGE);
	bi->version = EB_BOOTINFO_VERSION;
	bi->size = sizeof(*bi);
	bi->tsc_loader_entry = tsc0;
	bi->kernel_phys_start = klo;
	bi->kernel_phys_end = khi;
	bi->efi_system_table = (uint64_t)(uintptr_t)ST;
	bi->efi_runtime_services = (uint64_t)(uintptr_t)ST->runtime_services;
	bi->firmware_revision = ST->firmware_revision;
	if (ST->firmware_vendor) {
		size_t i = 0;
		for (; i < sizeof(bi->firmware_vendor) - 1 && ST->firmware_vendor[i]; i++)
			bi->firmware_vendor[i] = ST->firmware_vendor[i] < 0x80 ? (char)ST->firmware_vendor[i] : '?';
		bi->firmware_vendor[i] = 0;
	}
	find_tables(bi);
	setup_framebuffer(bi);

	/* Size the memory-map buffer with slack: the allocation itself changes the map. */
	efi_uintn_t msize = 0, mkey, dsize;
	uint32_t dver;
	s = BS->get_memory_map(&msize, NULL, &mkey, &dsize, &dver);
	if (s != EFI_BUFFER_TOO_SMALL)
		return fail("firmware refused to report its memory map size", s);
	msize += 32 * dsize;
	void *mbuf;
	if (EFI_ERROR(s = BS->allocate_pool(EfiLoaderData, msize, &mbuf)))
		return fail("cannot allocate the memory map buffer", s);

	say("Exiting boot services...\n");
	/* From here to the jump: no console output, no allocation. */
	for (int attempt = 0; attempt < 8; attempt++) {
		efi_uintn_t sz = msize;
		s = BS->get_memory_map(&sz, mbuf, &mkey, &dsize, &dver);
		if (EFI_ERROR(s))
			return fail("GetMemoryMap failed", s);
		s = BS->exit_boot_services(image, mkey);
		if (!EFI_ERROR(s)) {
			bi->memmap_addr = (uint64_t)(uintptr_t)mbuf;
			bi->memmap_size = sz;
			bi->memmap_desc_size = dsize;
			bi->memmap_desc_version = dver;
			((kernel_entry_t)(uintptr_t)entry)(bi, EMBERIX_BOOT_MAGIC_UEFI);
			for (;;)
				__asm__ volatile("cli; hlt");
		}
	}
	return fail("ExitBootServices kept failing (memory map changed)", s);
}
