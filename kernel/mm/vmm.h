/* SPDX-License-Identifier: Apache-2.0 */
/* 4-level x86-64 page tables. Table building is pure (host-testable); activation is arch code. */
#ifndef MM_VMM_H
#define MM_VMM_H
#include <emberix/types.h>
#include "../core/memmap.h"

#define VM_P   (1ULL << 0)
#define VM_W   (1ULL << 1)
#define VM_U   (1ULL << 2)
#define VM_PWT (1ULL << 3)
#define VM_PCD (1ULL << 4)
#define VM_PS  (1ULL << 7)
#define VM_NX  (1ULL << 63)     /* silently dropped when the CPU has no NX */
#define VM_FLAG_MASK (VM_P | VM_W | VM_U | VM_PWT | VM_PCD | VM_NX)

#define HUGE_SIZE (2 * MIB)

struct vmm_space {
	uint64_t pml4;          /* physical address of the top-level table */
};

/* Layout of the kernel image, from the linker script. All page aligned. */
struct kimage {
	uint64_t start, text_end, rodata_start, rodata_end, data_start, end;
};

void vmm_set_nx(bool supported);
bool vmm_new_space(struct vmm_space *s);

/* A private copy of the kernel's mapping for a Cup: the kernel's PML4 entries, with a private
 * PDPT for slot 0 so a Cup's own pages never land in the kernel's tables or another Cup's. */
bool vmm_clone_kernel_mapping(struct vmm_space *s);
bool vmm_map(struct vmm_space *s, uint64_t va, uint64_t pa, uint64_t flags);        /* 4 KiB */
/* The same, but every shared table on the way down is copied first: for a Cup's page that has to
 * live in a range the kernel also maps. */
bool vmm_map_private(struct vmm_space *s, uint64_t va, uint64_t pa, uint64_t flags);
bool vmm_map_huge(struct vmm_space *s, uint64_t va, uint64_t pa, uint64_t flags);   /* 2 MiB */
bool vmm_unmap(struct vmm_space *s, uint64_t va);                                    /* 4 KiB only */
bool vmm_translate(const struct vmm_space *s, uint64_t va, uint64_t *pa, uint64_t *flags);

/*
 * The bytes at va, as a pointer a caller can copy from or into directly, through the kernel's
 * window on the frame. The page offset is already in the pointer: a caller that wants the byte at
 * va adds nothing to it. *avail is how many bytes are usable before the next page.
 *
 * This exists because vmm_translate hands back a physical address that already carries the page
 * offset, which looks exactly like a page base and invites adding the offset a second time.
 * Three callers did, and every program address that was not page-aligned was read and written
 * 0xfb0 bytes off. Use this when the job is to copy bytes; use vmm_translate only when the
 * physical address itself is the thing wanted.
 */
void *vmm_window(const struct vmm_space *s, uint64_t va, size_t *avail);

/*
 * Identity map of RAM and MMIO up to max(4 GiB, top of memory), 2 MiB pages, with the
 * first 4 MiB in 4 KiB pages so the kernel image gets W^X and page 0 stays unmapped.
 * Areas the memory map does not know about (MMIO) are mapped uncached.
 */
bool vmm_build_kernel_space(struct vmm_space *s, const struct memmap *mm, const struct kimage *k,
			    uint64_t *mapped_top);

/*
 * Lists every page-table page reachable from root (any hierarchy, e.g. the firmware's).
 * Needs RAM identity mapped. Returns the count, or (size_t)-1 if more than max pages.
 */
size_t vmm_collect_tables(uint64_t root, uint64_t *out, size_t max);

/* arch/x86_64/paging.c */
void vmm_activate(const struct vmm_space *s);
void vmm_kernel_image(struct kimage *k);

/* The kernel's own address space, recorded at boot: a Cup starts from a copy of it. */
void vmm_set_kernel_space(const struct vmm_space *s);
const struct vmm_space *vmm_kernel_space(void);

#endif
