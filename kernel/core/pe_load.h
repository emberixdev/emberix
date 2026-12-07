/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Mapping a PE image into an address space, the way Windows does it.
 *
 * The reader (pe.c) decided the image is well formed. This is the part that acts on it:
 * reserve the image's span, map every page a section covers with that section's access, copy
 * the file bytes in, apply the base relocations, then fill the import table with the address
 * of a thunk per imported function.
 *
 * Two rules shape the whole file:
 *
 *   W^X. No page is ever writable and executable at once. The image is written through the
 *   kernel's own alias of each frame (the identity map), so a section's pages can be mapped
 *   read-only or execute-only while they are still being filled in. A section that asks for
 *   both write and execute is refused by name rather than mapped unsafely.
 *
 *   A missing import is an error, not a stand-in. If a library or an export is not there,
 *   loading fails with the number Windows would give the program (126 / 127), and the reason
 *   names the import.
 *
 * The thunks are generated here, one per imported function, in a page appended to the image:
 *   route       push the Win64 argument registers into Spark's registers, syscall, ret
 *   synthesize  syscall with the provider's name, ret
 *   deny        return the refusal code
 * so a native DLL's call into kernel32 becomes one Spark call with no interpreter in between.
 */
#ifndef CORE_PE_LOAD_H
#define CORE_PE_LOAD_H
#include <emberix/types.h>
#include "../mm/vmm.h"
#include "pe.h"
#include "dll.h"

#define PE_LOAD_MAX_THUNKS 256
#define PE_LOAD_NAME_MAX   96
#define PE_LOAD_MAX_RUNS   (PE_MAX_SECTIONS + 4)

enum pe_load_err {
	PE_LOAD_OK = 0,
	PE_LOAD_E_IMAGE,     /* the reader refused the image */
	PE_LOAD_E_BASE,      /* the load base is unusable */
	PE_LOAD_E_MEMORY,    /* out of physical pages */
	PE_LOAD_E_MAP,       /* the page tables refused a mapping */
	PE_LOAD_E_WX,        /* a section is writable and executable at once */
	PE_LOAD_E_RELOC,     /* malformed relocation, an image that cannot be moved, or a
			      * relocation type this loader does not apply */
	PE_LOAD_E_IMPORT,    /* an import names a library this system does not have */
	PE_LOAD_E_PROC,      /* an import names an export the library does not have */
	PE_LOAD_E_THUNKS,    /* more imports than the thunk page holds */
	PE_LOAD_E_OVERFLOW,  /* the image does not fit the space it was given */
};
const char *pe_load_err_str(enum pe_load_err e);
/* The number the program would see from LoadLibrary for this failure. */
uint32_t pe_load_win_error(enum pe_load_err e);

/* The relocation type the last load refused, or 0 when the refusal was not a type (a malformed
 * block, or an image with no relocation directory asked to load off its base). */
unsigned pe_load_last_reloc_type(void);

struct pe_loaded {
	uint64_t base;
	uint32_t image_size;
	uint32_t pages;
	uint32_t relocations;
	uint32_t imports;
	uint32_t thunks;
	uint32_t denied_imports;
	uint64_t thunk_va;
	/* The pages this load mapped, as runs of consecutive pages (image pages are not always
	 * contiguous: a gap between sections is left unmapped). Unload walks these runs, so it
	 * unmaps exactly what the load mapped and nothing a neighbour put in a gap. */
	uint32_t run_first[PE_LOAD_MAX_RUNS];
	uint32_t run_len[PE_LOAD_MAX_RUNS];
	uint32_t runs;
	char failed[PE_LOAD_NAME_MAX];   /* "kernel32.dll!Foo" when a load failed */
};

/*
 * Map and fix up one image into `space` at `base`. base == 0 means "at its preferred base".
 * `user` maps the pages for ring 3; a kernel-side test maps them supervisor-only so SMEP does
 * not stop the kernel from calling into the image.
 * Every page mapped by a call that returns anything but PE_LOAD_OK is unmapped and freed.
 */
enum pe_load_err pe_load(struct vmm_space *space, const struct pe_image *img, uint64_t base,
                         struct dll_registry *reg, bool user, struct pe_loaded *out);

/* When set, asked first for every named import: return the number of code bytes written to `code`
 * to bind the import to that stub, or 0 to fall through to the DLL registry. The Win32 gate uses it. */
/* The Win32 gate's entry page: returns the address of the fixed-stride slot for this import, or 0
 * when the gate does not serve it. The loader writes that address into the IAT, so a program's
 * gate call is a call to code the kernel wrote at an address the kernel knows. */
extern uint64_t (*pe_gate_hook)(const char *module, size_t mod_len, const char *fn, size_t fn_len);

extern size_t (*pe_stub_hook)(const char *module, size_t mod_len, const char *fn, size_t fn_len,
			      uint8_t *code, size_t cap);

/* Unmap every page this load mapped and free the frames. */
void pe_unload(struct vmm_space *space, const struct pe_loaded *l);

/* The address of an export in a loaded image, or 0 when there is no such export. */
uint64_t pe_loaded_export(const struct pe_loaded *l, const struct pe_image *img, const char *name,
                          size_t len);

#endif
