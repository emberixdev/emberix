/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The boot-time proof that the DLL layer works.
 *
 * Three things are shown here, in the order the layer was built:
 *   1. the registry: which system libraries exist, the three answers a name can get (routed,
 *      synthesized, denied), and the two failures (no such library, no such export) with the
 *      numbers Windows uses
 *   2. a real PE image: mapped into an address space, its absolute addresses relocated, its
 *      import resolved to a generated thunk
 *   3. code out of that image actually running, reading a value through a relocated pointer,
 *      which only works if everything above did
 *
 * Every step that can fail prints why and skips the rest; nothing here can stop the boot.
 */
#include <kernel.h>
#include <emberix/spark.h>
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "cup.h"
#include "dll.h"
#include "pe.h"
#include "pe_load.h"

extern const uint8_t builtin_testdll[];
extern const size_t builtin_testdll_size;

static struct dll_registry *registry;

static void show_import(const char *mod, const char *name)
{
	struct apimap_result r;
	struct dll_module *m = NULL;
	enum dll_status st = dll_resolve(registry, mod, strlen(mod), name, strlen(name), &r, &m);
	if (st != DLL_OK) {
		kprintf("      %-28s %-22s %s (%u)\n", name, dll_status_name(st),
			st == DLL_E_PROC_NOT_FOUND ? "ERROR_PROC_NOT_FOUND" : "ERROR_MOD_NOT_FOUND",
			(unsigned)dll_status_error(st));
		return;
	}
	if (r.action == APIMAP_ROUTE)
		kprintf("      %-28s route      -> Spark %u %s\n", name,
			(unsigned)(r.spark - spark_calls) + 1, r.spark->name);
	else if (r.action == APIMAP_SYNTH)
		kprintf("      %-28s synthesize -> '%s'\n", name, r.detail);
	else
		kprintf("      %-28s deny       (%s)\n", name, r.detail);
}

static void show_modules(void)
{
	for (unsigned i = 0; i < registry->count; i++) {
		const struct dll_module *m = &registry->mod[i];
		unsigned route = 0, synth = 0, deny = 0;
		for (uint32_t k = 0; k <= m->api.mask; k++) {
			const struct flxm_entry *e = &m->api.tab[k];
			if (!e->name_len)
				continue;
			switch ((enum apimap_action)e->action) {
			case APIMAP_ROUTE: route++; break;
			case APIMAP_SYNTH: synth++; break;
			default: deny++; break;
			}
		}
		kprintf("      %-14s %3u exports (%u route, %u synthesize, %u deny)\n", m->name,
			dll_export_count(m), route, synth, deny);
	}
}

static bool peek64(struct vmm_space *s, uint64_t va, uint64_t *out)
{
	uint64_t pa = 0, fl = 0;
	if (!vmm_translate(s, va, &pa, &fl))
		return false;
	memcpy(out, pmm_p2v(pa), 8);
	return true;
}

static bool run_native_test(void)
{
	struct pe_image img;
	enum pe_err pe = pe_parse(&img, builtin_testdll, builtin_testdll_size);
	if (pe != PE_OK) {
		kprintf("      test image rejected: %s\n", pe_err_str(pe));
		return false;
	}
	kprintf("      test image: %u sections, %u exports, %s\n", img.section_count,
		pe_export_count(&img), img.dll ? "a DLL" : "an executable");

	/*
	 * Load it somewhere other than its preferred base on purpose: at the same base every
	 * relocation would add zero and prove nothing.
	 */
	struct vmm_space space;
	if (!vmm_new_space(&space) || !vmm_clone_kernel_mapping(&space)) {
		kprintf("      cannot build an address space for the test\n");
		return false;
	}
	const uint64_t base = USER_BASE + 0x20000000ULL;
	struct pe_loaded l;
	enum pe_load_err e = pe_load(&space, &img, base, registry, false, &l);
	if (e != PE_LOAD_OK) {
		kprintf("      load failed: %s (%u)%s%s\n", pe_load_err_str(e),
			(unsigned)pe_load_win_error(e), l.failed[0] ? ", import " : "", l.failed);
		return false;
	}
	kprintf("      loaded at %#llx (preferred %#llx): %u pages, %u relocations, %u import%s\n",
		(unsigned long long)l.base, (unsigned long long)img.image_base, l.pages,
		l.relocations, l.imports, l.imports == 1 ? "" : "s");

	uint64_t thunk = 0;
	if (!peek64(&space, l.base + 0x2130, &thunk) || thunk != l.thunk_va) {
		kprintf("      the import table does not point at the thunk (%#llx, wanted %#llx)\n",
			(unsigned long long)thunk, (unsigned long long)l.thunk_va);
		pe_unload(&space, &l);
		return false;
	}
	kprintf("      import kernel32.dll!GetCurrentProcessId -> thunk %#llx (synthesize 'cup-id')\n",
		(unsigned long long)thunk);

	typedef uint64_t (*fn_t)(void);
	uint64_t entry = pe_loaded_export(&l, &img, "test_entry", 10);
	uint64_t read = pe_loaded_export(&l, &img, "test_read", 9);
	bool ok = false;
	if (!entry || !read) {
		kprintf("      the exports the test needs are missing\n");
	} else {
		const struct vmm_space *kern = vmm_kernel_space();
		vmm_activate(&space);
		uint64_t a = ((fn_t)(uintptr_t)entry)();
		uint64_t b = ((fn_t)(uintptr_t)read)();
		vmm_activate(kern);
		kprintf("      test_entry() = %llu (expected 4242)\n", (unsigned long long)a);
		kprintf("      test_read()  = %llu (expected 7: a pointer relocated to the load base)\n",
			(unsigned long long)b);
		ok = a == 4242 && b == 7;
	}
	pe_unload(&space, &l);
	return ok;
}

/* Returns true when the whole layer worked. Never panics: a failure is a skipped layer. */
bool bringup_dll(void)
{
	kprintf("DLLs: system libraries are Cinder modules, not files on disk\n");
	registry = dll_global_init();
	if (!registry) {
		kprintf("      [skip] the registry refused to load: the system DLL table is invalid\n");
		return false;
	}
	show_modules();
	show_import("kernel32.dll", "CreateFileW");
	show_import("kernel32.dll", "GetCurrentProcessId");
	show_import("kernel32.dll", "CreateProcessW");
	show_import("kernel32.dll", "Frobnicate");
	show_import("shell32.dll", "ShellExecuteW");

	kprintf("      native image, mapped and run:\n");
	bool ok = run_native_test();
	if (!ok)
		kprintf("      [skip] the native DLL test did not complete; the rest of the boot continues\n");
	return ok;
}
