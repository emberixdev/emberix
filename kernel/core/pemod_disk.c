/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pemod_disk.h"
#include "../fs/vfs.h"
#include "../mm/heap.h"

/* The bytes of each module, because the module table keeps a pointer to the image it parsed and
 * the file's own bytes may be reused or freed. Owned here, so the table stays free of the heap. */
static uint8_t *copies[PEMOD_MAX];

void pemod_disk_reset(void)
{
	for (int i = 0; i < PEMOD_MAX; i++) {
		if (copies[i]) {
			kfree(copies[i]);
			copies[i] = NULL;
		}
	}
	pemod_reset();
}

/* "kernel32" and "KERNEL32.DLL" name the same file, so every lookup asks for the .dll form. */
static bool file_name(const char *name, char *out, size_t cap)
{
	size_t n = 0;
	while (name && name[n] && n + 5 < cap) {
		char c = name[n];
		out[n] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
		n++;
	}
	if (n == 0)
		return false;
	out[n] = '\0';
	if (n >= 4 && out[n - 4] == '.' && out[n - 3] == 'd' && out[n - 2] == 'l' &&
	    out[n - 1] == 'l')
		return true;
	out[n++] = '.';
	out[n++] = 'd';
	out[n++] = 'l';
	out[n++] = 'l';
	out[n] = '\0';
	return true;
}

/* The table keys a module by its bare name: "libb", "libb.dll" and "LIBB.DLL" are one entry. */
static void mod_name(const char *name, char *out, size_t cap)
{
	size_t n = 0;
	while (name && name[n] && n + 1 < cap) {
		char c = name[n];
		out[n] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
		n++;
	}
	out[n] = '\0';
	if (n > 4 && out[n - 4] == '.' && out[n - 3] == 'd' && out[n - 2] == 'l' && out[n - 1] == 'l')
		out[n - 4] = '\0';
}

bool pemod_locate(const char *name, const char *app_dir, char *path, size_t cap)
{
	char file[PEMOD_NAME_MAX + 8];
	if (!name || !name[0] || !path || cap < 8 || !file_name(name, file, sizeof file))
		return false;
	path[0] = '\0';
	/* the program's own directory first: a program that ships its own library gets it */
	if (app_dir && app_dir[0]) {
		int n = ksnprintf(path, cap, "%s/%s", app_dir, file);
		if (n > 0 && (size_t)n < cap && vfs_find(path) >= 0)
			return true;
	}
	int n = ksnprintf(path, cap, "%s/%s", PEMOD_SYS_DIR, file);
	if (n > 0 && (size_t)n < cap && vfs_find(path) >= 0)
		return true;
	path[0] = '\0';
	return false;
}

int pemod_load(struct vmm_space *space, struct dll_registry *reg, const char *name,
	       const char *app_dir, bool user, struct pe_loaded *out)
{
	if (!space) {
		pemod_why_set("there is no address space to load into");
		return -1;
	}
	char mod[PEMOD_NAME_MAX];
	mod_name(name, mod, sizeof mod);
	if (!mod[0]) {
		pemod_why_set("that module has no name");
		return -1;
	}
	if (pemod_find(mod) >= 0) {
		pemod_why_set("that module is already loaded");
		return -1;
	}
	if (pemod_count() >= PEMOD_MAX) {
		pemod_why_set("the module table is full");
		return -1;
	}
	char path[PEMOD_PATH_MAX];
	if (!pemod_locate(name, app_dir, path, sizeof path)) {
		pemod_why_set("no such module in the program's directory or " PEMOD_SYS_DIR);
		return -1;
	}
	int node = vfs_find(path);
	size_t size = vfs_size(node);
	if (size == 0 || size > PEMOD_IMAGE_MAX) {
		pemod_why_set("the image's size is out of range");
		return -1;
	}
	uint8_t *bytes = kmalloc(size);
	if (!bytes) {
		pemod_why_set("no memory for the image");
		return -1;
	}
	if (vfs_read(node, 0, bytes, size) != size) {
		kfree(bytes);
		pemod_why_set("the image could not be read");
		return -1;
	}
	struct pe_image img;
	enum pe_err e = pe_parse(&img, bytes, size);
	if (e != PE_OK) {
		kfree(bytes);
		pemod_why_set(pe_err_str(e));
		return -1;
	}
	/* At its preferred base when that is free. A second module usually prefers the same base
	 * its author picked, so a taken base is not a failure: the image is relocatable, so try a
	 * few bases above it before giving up. */
	struct pe_loaded l;
	enum pe_load_err le = pe_load(space, &img, 0, reg, user, &l);
	if (le != PE_LOAD_OK) {
		uint64_t preferred = img.image_base;
		for (unsigned i = 1; i <= 8 && le != PE_LOAD_OK; i++) {
			uint64_t alt = preferred + (uint64_t)i * 0x1000000ull;
			le = pe_load(space, &img, alt, reg, user, &l);
		}
	}
	if (le != PE_LOAD_OK) {
		kfree(bytes);
		pemod_why_set(pe_load_err_str(le));
		return -1;
	}
	if (!pemod_add(mod, bytes, size, l.base)) {
		kfree(bytes);
		return -1;
	}
	int idx = pemod_find(mod);
	copies[idx] = bytes;
	if (out)
		*out = l;
	return idx;
}
