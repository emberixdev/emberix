/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Loading a module from the file system: the search order, the read, the mapping and the
 * registration.
 *
 * The file is the real test DLL the other loader tests use, written into a real VFS over real
 * frames and mapped into a real address space over a real arena, so what this checks is the path
 * a program's own DLL takes and not a stand-in for it.
 */
#include <string.h>
#include <stdlib.h>
#include <kernel.h>
#include "../kernel/mm/pmm.h"
#include "../kernel/mm/vmm.h"
#include "../kernel/mm/heap.h"
#include "../kernel/fs/vfs.h"
#include "../kernel/core/pe.h"
#include "../kernel/core/dll.h"
#include "../kernel/core/pemod.h"
#include "../kernel/core/pemod_disk.h"
#include "testdll_layout.h"
#include "harness.h"

#define ARENA (24 * MIB)

extern const uint8_t builtin_testdll[];
extern const size_t builtin_testdll_size;

static struct vmm_space space;

static void put(const char *dir, const char *name, const uint8_t *bytes, size_t n)
{
	int d = vfs_find(dir);
	CHECK(d >= 0);
	int f = vfs_create(d, name);
	CHECK(f >= 0);
	if (f >= 0)
		CHECK(vfs_set_contents(f, bytes, n));
}

static bool mapped(struct vmm_space *s, uint64_t va)
{
	uint64_t pa = 0, fl = 0;
	return vmm_translate(s, va, &pa, &fl);
}

int main(void)
{
	uint8_t *arena = aligned_alloc(4096, ARENA);
	struct mm_raw raw[] = {
		{ 0x0, 0x9F000, MEM_USABLE },
		{ 0x100000, 23 * MIB, MEM_USABLE },
		{ 0x200000, 0x30000, MEM_KERNEL },
	};
	struct memmap mm;
	CHECK(memmap_build(&mm, raw, 3));
	struct memmap lo = mm;
	size_t k = 0;
	for (size_t i = 0; i < lo.count; i++)
		if (lo.r[i].base < ARENA && lo.r[i].type == MEM_USABLE) {
			if (lo.r[i].base + lo.r[i].length > ARENA)
				lo.r[i].length = ARENA - lo.r[i].base;
			lo.r[k++] = lo.r[i];
		}
	lo.count = k;
	CHECK(pmm_init(&lo, (uintptr_t)arena));
	vmm_set_nx(true);
	struct kimage ki = { 0x200000, 0x210000, 0x210000, 0x218000, 0x218000, 0x230000 };
	struct vmm_space kern;
	uint64_t top = 0;
	CHECK(vmm_build_kernel_space(&kern, &mm, &ki, &top));
	vmm_set_kernel_space(&kern);
	heap_init();
	CHECK(vfs_init(NULL, 0));

	CHECK(vfs_mkdirs("/Apps/prog"));
	CHECK(vfs_mkdirs(PEMOD_SYS_DIR));
	static const uint8_t junk[32] = { 'M', 'Z', 0x90, 1, 2, 3 };
	put("/Apps/prog", "mine.dll", builtin_testdll, builtin_testdll_size);
	put("/Apps/prog", "bad.dll", junk, sizeof junk);
	put(PEMOD_SYS_DIR, "libb.dll", builtin_testdll, builtin_testdll_size);

	/* ---------- the search order ---------- */
	char path[PEMOD_PATH_MAX];
	CHECK(pemod_locate("mine.dll", "/Apps/prog", path, sizeof path));
	CHECK(strcmp(path, "/Apps/prog/mine.dll") == 0);
	CHECK(pemod_locate("mine", "/Apps/prog", path, sizeof path));
	CHECK(strcmp(path, "/Apps/prog/mine.dll") == 0);
	put("/Apps/prog", "libb.dll", junk, sizeof junk);
	CHECK(pemod_locate("libb.dll", "/Apps/prog", path, sizeof path));
	CHECK(strcmp(path, "/Apps/prog/libb.dll") == 0);
	CHECK(pemod_locate("nothing-here", "/Apps/prog", path, sizeof path) == false);
	CHECK(path[0] == '\0');
	CHECK(pemod_locate("", "/Apps/prog", path, sizeof path) == false);
	CHECK(pemod_locate(NULL, "/Apps/prog", path, sizeof path) == false);
	CHECK(pemod_locate("libb", NULL, path, sizeof path));
	CHECK(strcmp(path, PEMOD_SYS_DIR "/libb.dll") == 0);

	/* ---------- loading one ---------- */
	struct dll_registry reg;
	CHECK(dll_registry_init(&reg, dll_builtin, dll_builtin_count));
	pemod_disk_reset();
	CHECK(pemod_count() == 0);
	CHECK(vmm_new_space(&space) && vmm_clone_kernel_mapping(&space));

	struct pe_loaded l;
	int m = pemod_load(&space, &reg, "libb", "/Apps/nowhere", false, &l);
	CHECK(m == 0);
	CHECK(pemod_count() == 1);
	CHECK(pemod_find("libb") == 0);
	CHECK(l.base == 0x180000000ull);
	CHECK(pemod_at(0) && pemod_at(0)->base == l.base);
	CHECK(mapped(&space, l.base + TESTDLL_TEXT_RVA));
	CHECK(pemod_export(0, "test_entry") == l.base + TESTDLL_TEXT_RVA);

	CHECK(pemod_load(&space, &reg, "libb.dll", NULL, false, NULL) == -1);
	CHECK(strstr(pemod_why(), "already loaded") != NULL);
	CHECK(pemod_load(&space, &reg, "absent", NULL, false, NULL) == -1);
	CHECK(strstr(pemod_why(), PEMOD_SYS_DIR) != NULL);
	CHECK(pemod_load(&space, &reg, "bad", "/Apps/prog", false, NULL) == -1);
	CHECK(pemod_why()[0] != '\0');
	CHECK(pemod_count() == 1);
	int m2 = pemod_load(&space, &reg, "mine", "/Apps/prog", false, &l);
	if (m2 < 0)
		fprintf(stderr, "  second module: %s\n", pemod_why());
	CHECK(m2 == 1);
	if (l.base != 0x180000000ull)
		fprintf(stderr, "  second base: %llx\n", (unsigned long long)l.base);
	CHECK(l.base != 0x180000000ull);
	CHECK(l.base > 0x180000000ull && (l.base & 0xfffull) == 0);
	CHECK(mapped(&space, l.base + TESTDLL_TEXT_RVA));

	/* ---------- forgetting ---------- */
	pemod_disk_reset();
	CHECK(pemod_count() == 0);
	CHECK(pemod_find("libb") < 0);
	/* a fresh space loads the same module again at its preferred base */
	CHECK(vmm_new_space(&space) && vmm_clone_kernel_mapping(&space));
	CHECK(pemod_load(&space, &reg, "libb", NULL, false, NULL) == 0);
	pemod_disk_reset();
	TEST_DONE();
}
