/* SPDX-License-Identifier: Apache-2.0 */
/* Milestones 1 and 2 (boot, memory) plus the route engine and Ember Time. */
#include <kernel.h>
#include <emberix/layout.h>
#include "arch/x86_64/cpu.h"
#include "console/fbcon.h"
#include "core/boot.h"
#include "core/acpi.h"
#include "core/bringup.h"
#include "core/ntver.h"

extern uint64_t g_boot_arg, g_boot_magic, g_entry_tsc;
uint8_t boot_stack[BOOT_STACK_SIZE] __aligned(16);

static const void *identity_map(uint64_t phys, uint64_t len, void *ctx)
{
	(void)ctx;
	/* Milestone 1: first 4 GiB identity mapped on both boot paths. */
	if (phys + len > 4 * GIB || phys + len < phys)
		return NULL;
	return (const void *)(uintptr_t)phys;
}

static void print_memmap(const struct memmap *mm)
{
	kprintf("Memory map (%zu regions):\n", mm->count);
	for (size_t i = 0; i < mm->count; i++) {
		const struct mem_region *r = &mm->r[i];
		kprintf("  %016llx-%016llx %-12s %8llu KiB\n", (unsigned long long)r->base,
			(unsigned long long)(r->base + r->length - 1), mem_type_name(r->type),
			(unsigned long long)(r->length / KIB));
	}
	uint64_t usable = mm->total[MEM_USABLE] + mm->total[MEM_BOOTLOADER] + mm->total[MEM_ACPI_RECLAIM];
	kprintf("  usable now: %llu MiB, after reclaim: %llu MiB, kernel image: %llu KiB\n",
		(unsigned long long)(mm->total[MEM_USABLE] / MIB), (unsigned long long)(usable / MIB),
		(unsigned long long)(mm->total[MEM_KERNEL] / KIB));
}

static void print_acpi(const struct acpi_info *a)
{
	if (!a->valid) {
		console_set_color(COL_WARN, COL_BG);
		kprintf("ACPI: unavailable (%s)\n", a->error);
		console_set_color(COL_FG, COL_BG);
		return;
	}
	kprintf("ACPI: revision %u (%s), OEM '%s', %u tables:", a->revision,
		a->using_xsdt ? "XSDT" : "RSDT", a->oem, a->table_count);
	for (uint32_t i = 0; i < a->table_count; i++)
		kprintf(" %.4s", a->tables[i]);
	kprintf("\n");
	if (a->has_madt) {
		kprintf("      MADT: %u CPU(s) (%u enabled), LAPIC at %#llx, %u I/O APIC(s), legacy PIC: %s\n",
			a->cpu_count, a->cpu_enabled, (unsigned long long)a->lapic_base,
			a->ioapic_count, a->pcat_compat ? "yes" : "no");
		for (uint32_t i = 0; i < a->ioapic_count; i++)
			kprintf("      IOAPIC %u at %#x, GSI base %u\n", a->ioapic[i].id,
				a->ioapic[i].addr, a->ioapic[i].gsi_base);
	} else {
		kprintf("      no MADT: assuming a single CPU\n");
	}
}

static __noreturn void early_fail(const char *msg)
{
	/* Console may not exist yet; serial is initialised first so this still reaches a log. */
	kprintf("\nEmberix cannot start: %s\n", msg);
	halt_forever();
}

__noreturn void kmain(void)
{
	console_attach_serial();

	const char *err = NULL;
	if (!boot_parse(g_boot_arg, g_boot_magic, &err))
		early_fail(err);
	if (g_boot.fb_valid && !fbcon_init(&g_boot.fb)) {
		kprintf("[warn] framebuffer %ux%u bpp %u not usable, serial only\n",
			g_boot.fb.width, g_boot.fb.height, g_boot.fb.bpp);
		g_boot.fb_valid = false;
	}

	console_set_color(COL_EMBER, COL_BG);
	kprintf("%s\n", EMBERIX_BANNER);
	console_set_color(COL_FG, COL_BG);
	kprintf("Water takes the shape of the cup. Route, don't emulate.\n\n");

	kprintf("Firmware: %s", firmware_name(g_boot.fw));
	if (g_boot.fw == FW_UEFI)
		kprintf(" (vendor '%s', revision %#x)", g_boot.fw_vendor, g_boot.fw_revision);
	else
		kprintf(" (boot drive %#x)", g_boot.boot_drive);
	kprintf("\n");
	if (g_boot.fb_valid)
		kprintf("Display:  %ux%u, %u bpp framebuffer at %#llx\n", g_boot.fb.width,
			g_boot.fb.height, g_boot.fb.bpp, (unsigned long long)g_boot.fb.base);
	else
		kprintf("Display:  no framebuffer, serial console only\n");
	if (!serial_present())
		kprintf("Serial:   COM1 not present\n");

	cpu_detect();
	cpu_print();
	cpu_enable_protections();
	gdt_init();
	idt_init();
	pic_disable();
	kprintf("CPU init: GDT+TSS loaded, IDT with 256 gates (IST for #DF/NMI/#MC), PIC masked,\n"
		"          WP%s%s%s%s enabled, stack protector armed\n",
		g_cpu.nx ? " NX" : "", g_cpu.smep ? " SMEP" : "", g_cpu.smap ? " SMAP" : "",
		g_cpu.umip ? " UMIP" : "");

	bringup_reserve_live_tables();
	static struct memmap mm;
	if (!boot_build_memmap(&mm))
		kpanic("memory map is too large or inconsistent (raw entries: %zu%s)",
		       g_boot.raw_count, g_boot.raw_truncated ? ", truncated" : "");
	print_memmap(&mm);
	if (mm.total[MEM_USABLE] < 16 * MIB)
		kpanic("only %llu MiB of usable memory; Emberix needs at least 16 MiB",
		       (unsigned long long)(mm.total[MEM_USABLE] / MIB));

	static struct acpi_info acpi;
	uint64_t rsdp = g_boot.rsdp ? g_boot.rsdp : acpi_find_rsdp(identity_map, NULL);
	acpi_parse(&acpi, rsdp, identity_map, NULL);
	print_acpi(&acpi);

	uint64_t khz = tsc_calibrate_khz();
	uint64_t now = rdtsc();
	if (khz) {
		kprintf("TSC: %llu.%03llu MHz (PIT-calibrated)\n", (unsigned long long)(khz / 1000),
			(unsigned long long)(khz % 1000));
		if (g_boot.tsc_loader && g_entry_tsc > g_boot.tsc_loader)
			kprintf("Boot timing: loader -> kernel entry %llu ms, kernel init %llu ms, total %llu ms\n",
				(unsigned long long)((g_entry_tsc - g_boot.tsc_loader) / khz),
				(unsigned long long)((now - g_entry_tsc) / khz),
				(unsigned long long)((now - g_boot.tsc_loader) / khz));
		else
			kprintf("Boot timing: kernel init %llu ms\n",
				(unsigned long long)((now - g_entry_tsc) / khz));
	} else {
		kprintf("TSC: calibration failed (no PIT?); timing unavailable\n");
	}

	kprintf("\n");
	bringup_memory(&mm);
	bringup_time(khz);
	bringup_route();
	bringup_api();
	{
		const struct nt_version *v = ntv_current();
		kprintf("Personality: %s, reporting NT %u.%u build %u (selectable: %s)\n", v->name,
			v->major, v->minor, v->build, "ntver <11|11-23h2|10|8.1|7>");
	}
	bringup_dll();
	bringup_timer(khz, acpi.lapic_base);
	bringup_sched(khz);
	bringup_cup();
	bringup_fs();
	bringup_gate_probe();
	bringup_drivers();
	if (khz)
		bringup_bench(khz);

	console_set_color(COL_GOOD, COL_BG);
	kprintf("\nMilestones 1 to 5: boot, memory, timer and scheduler, the SYSCALL path, the first program\n"
		"in a Cup, and the Hearth desktop with its shell: EMBERIX BOOT OK\n");
	console_set_color(COL_FG, COL_BG);
	kprintf("Not started yet: a disk filesystem, the embedded Lua Shape Manager, interrupt-driven input,\n"
		"and running Win32 programs (this build reads and maps PE images, and says so). SMP runs one\n"
		"CPU today; the scheduler is already per-CPU. See docs/DESKTOP.md.\n");

	bringup_desktop();
	kprintf("\nEmberix: nothing left to do. Halt.\n");

#ifdef EMBERIX_PANIC_TEST
	kprintf("PANIC_TEST: executing ud2 on purpose...\n");
	__asm__ volatile("ud2");
#endif
#ifdef EMBERIX_SELFTEST
	outl(0xF4, 0x10);        /* QEMU isa-debug-exit: process exits with status 33 */
#endif
	halt_forever();
}
