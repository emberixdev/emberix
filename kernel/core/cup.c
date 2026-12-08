/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include <emberix/layout.h>
#include "../mm/pmm.h"
#include "../mm/vmm.h"
#include "../arch/x86_64/cpu.h"
#include "../time/eclock.h"
#include "../route/route.h"
#include "cup.h"
#include "up.h"
#include "../fs/vfs.h"
#include "../arch/x86_64/syscall.h"
#include "pe.h"
#include "pe_load.h"
#include "dll.h"
#include "../arch/x86_64/trap.h"   /* exception_name for the fault line */
#include "elf.h"
#include "sched.h"

#define ADDR_MASK 0x000FFFFFFFFFF000ULL

static struct cup *current;
/* The Cup that is running, for the window manager: a click in a window has a Cup id, not a
 * pointer. One Cup at a time, so one slot. */
static struct cup *live;
static struct thread *boot_waiter;
static uint32_t next_cup_id = 1;

struct cup *cup_current(void) { return current; }
void cup_set_current(struct cup *c) { current = c; }

uint32_t cup_cap_bit(uint8_t cap) { return cap == SPARK_CAP_NONE ? 0u : (1u << cap); }

bool cup_has_cap(const struct cup *c, uint8_t cap)
{
	if (!c)
		return false;
	if (cap == SPARK_CAP_NONE)
		return true;
	return (c->caps & cup_cap_bit(cap)) != 0;
}

/* ---------------------------------------------------------------- user memory */
bool cup_user_ok(const struct cup *c, uint64_t ptr, uint64_t len)
{
	return c && cup_range_allows(c->range, c->ranges, ptr, len, false);
}

/* The kernel never follows a program's address. A pointer a program passed is a number: it is
 * translated through that Cup's own tables, and the bytes are read out of the frame through the
 * kernel's window on it (pmm_p2v). That is what makes a syscall safe to run on the kernel's own
 * address space - the program's virtual addresses mean nothing there, and nothing needs them to. */
/* One rule for a 32-bit Cup, in one place: a pointer from it is zero-extended, and anything
 * that would reach at or above 4 GiB is refused rather than truncated. The range check below
 * would refuse such an address too, since a 32-bit Cup cannot own a range up there - this is the
 * earlier, cheaper guard, and the one that says why. */
static bool cup_ptr_ok(const struct cup *c, uint64_t va, size_t len)
{
	if (!c)
		return false;
	if (!c->user32)
		return true;
	return va < USER32_LIMIT && len <= USER32_LIMIT - va;
}

bool cup_copy_in(const struct cup *c, void *dst, uint64_t src, size_t len)
{
	if (!cup_ptr_ok(c, src, len) || !cup_range_allows(c->range, c->ranges, src, len, false))
		return false;
	uint8_t *d = dst;
	while (len) {
		size_t avail = 0;
		void *w = vmm_window(&c->space, src, &avail);
		if (!w)
			return false;           /* a range the Cup owns but never mapped */
		size_t n = avail < len ? avail : len;
		memcpy(d, w, n);
		d += n;
		src += n;
		len -= n;
	}
	return true;
}

bool cup_copy_out(const struct cup *c, uint64_t dst, const void *src, size_t len)
{
	if (!cup_ptr_ok(c, dst, len) || !cup_range_allows(c->range, c->ranges, dst, len, true))
		return false;
	const uint8_t *s = src;
	while (len) {
		size_t avail = 0;
		void *w = vmm_window(&c->space, dst, &avail);
		if (!w)
			return false;
		size_t n = avail < len ? avail : len;
		memcpy(w, s, n);
		s += n;
		dst += n;
		len -= n;
	}
	return true;
}

/* A 32-bit program's pages: below 4 GiB, mapped into this Cup's own copy of the tables that
 * describe that range. The refusal is a refusal, not a clamp - an image that does not fit says so
 * with a reason, because a program silently given less address space than it asked for is a bug
 * that shows up somewhere else entirely. */
bool cup_map_file_range_low(struct cup *c, int node, uint64_t va, size_t len, const char **err)
{
	const char *dummy = "";
	if (!err)
		err = &dummy;
	if (!c || node < 0 || len == 0 || (va & (PAGE_SIZE - 1))) {
		*err = "not a page-aligned range to map";
		return false;
	}
	if (va == 0) {
		*err = "the null page is not a program's to map";
		return false;
	}
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	size_t size = vfs_size(node);
	if (len > size)
		len = size;
	if (va + len > USER32_LIMIT || va + len < va) {
		*err = "the image does not fit below 4 GiB";
		return false;
	}
	uint64_t span = (uint64_t)((len + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1));
	uint64_t end = va + span;
	for (uint64_t a = va; a < end; a += PAGE_SIZE) {
		uint64_t pa = pmm_alloc_zero(0);
		if (!pa) {
			*err = "out of memory while mapping the file";
			return false;
		}
		size_t off = (size_t)(a - va);
		size_t n = len - off;
		if (n > PAGE_SIZE)
			n = PAGE_SIZE;
		if ((size_t)vfs_read(node, off, (void *)pmm_p2v(pa), n) != n) {
			*err = "the file could not be read into the page";
			return false;
		}
		if (!vmm_map_private(&c->space, a, pa, VM_P | VM_U | VM_W | VM_NX)) {
			*err = "cannot map a file page below 4 GiB";
			return false;
		}
	}
	c->range[c->ranges].start = va;
	c->range[c->ranges].end = end;
	c->range[c->ranges].flags = VM_P | VM_U | VM_W | VM_NX;
	c->ranges++;
	c->user32 = true;
	return true;
}
bool cup_map_file_at(struct cup *c, int node, uint64_t va, size_t foff, size_t len,
                     uint64_t flags, const char **err)
{
	const char *dummy = "";
	if (!err)
		err = &dummy;
	if (!c || node < 0 || len == 0 || (va & (PAGE_SIZE - 1))) {
		*err = "not a page-aligned range to map";
		return false;
	}
	if (va == 0) {
		*err = "the null page is not a program's to map";
		return false;
	}
	size_t size = vfs_size(node);
	if (foff >= size) {
		*err = "the file offset is past the end of the file";
		return false;
	}
	if (len > size - foff)
		len = size - foff;
	if (va + len > USER32_LIMIT || va + len < va) {
		*err = "the image does not fit below 4 GiB";
		return false;
	}
	uint64_t span = (uint64_t)((len + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1));
	for (uint64_t a = va; a < va + span; a += PAGE_SIZE) {
		uint64_t pa = pmm_alloc_zero(0);
		if (!pa) {
			*err = "out of memory while mapping the file";
			return false;
		}
		size_t off = (size_t)(a - va);
		size_t n = len - off;
		if (n > PAGE_SIZE)
			n = PAGE_SIZE;
		if ((size_t)vfs_read(node, foff + off, (void *)pmm_p2v(pa), n) != n) {
			*err = "the file could not be read into the page";
			return false;
		}
		if (!vmm_map_private(&c->space, a, pa, flags)) {
			*err = "cannot map a file page below 4 GiB";
			return false;
		}
	}
	c->user32 = true;
	return true;
}

bool cup_add_range(struct cup *c, uint64_t start, uint64_t end, uint64_t flags)
{
	if (!c || end <= start || c->ranges == CUP_MAX_RANGES)
		return false;
	c->range[c->ranges].start = start;
	c->range[c->ranges].end = end;
	c->range[c->ranges].flags = flags;
	c->ranges++;
	return true;
}

/* ---- the typed program pointer (see up.h) ---- */

bool up_range_ok(const struct cup *c, struct up p, size_t len, bool write)
{
	return cup_ptr_ok(c, p.va, len) && cup_range_allows(c->range, c->ranges, p.va, len, write);
}

bool up_copy_in(const struct cup *c, void *dst, struct up src, size_t len)
{
	return up_range_ok(c, src, len, false) && cup_copy_in(c, dst, src.va, len);
}

bool up_copy_out(const struct cup *c, struct up dst, const void *src, size_t len)
{
	return up_range_ok(c, dst, len, true) && cup_copy_out(c, dst.va, src, len);
}

/* ---------------------------------------------------------------- address space */

bool cup_create(struct cup *c, const char *name, const struct route_table *routes,
		const struct apimap *api, uint32_t caps)
{
	memset(c, 0, sizeof(*c));
	c->id = next_cup_id++;
	size_t i = 0;
	for (; name && name[i] && i < CUP_NAME_MAX; i++)
		c->name[i] = name[i];
	c->name[i] = '\0';
	c->routes = routes;
	c->api = api;
	c->caps = caps;
	if (!vmm_new_space(&c->space))
		return false;
	return vmm_clone_kernel_mapping(&c->space);
}

static bool map_segment(struct cup *c, const struct elf_image *img, const struct elf_segment *s,
			const uint8_t *blob, const char **err)
{
	uint64_t first = s->vaddr & ~(PAGE_SIZE - 1);
	uint64_t last = (s->vaddr + s->memsz + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
	uint64_t flags = VM_P | VM_U | ((s->flags & 2) ? VM_W : 0) | ((s->flags & 1) ? 0 : VM_NX);
	(void)img;
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many segments for this Cup";
		return false;
	}
	for (uint64_t va = first; va < last; va += PAGE_SIZE) {
		uint64_t pa = pmm_alloc_zero(0);
		if (!pa) {
			*err = "out of memory while loading the program";
			return false;
		}
		/* Copy the file bytes that fall inside this page; the rest stays zero (BSS). */
		uint64_t file_start = s->vaddr;
		uint64_t file_end = s->vaddr + s->filesz;
		uint64_t lo = va > file_start ? va : file_start;
		uint64_t hi = (va + PAGE_SIZE) < file_end ? (va + PAGE_SIZE) : file_end;
		if (lo < hi)
			memcpy((uint8_t *)pmm_p2v(pa) + (lo - va), blob + s->offset + (lo - s->vaddr), hi - lo);
		if (!vmm_map(&c->space, va, pa, flags)) {
			*err = "cannot map a program page (address already in use?)";
			return false;
		}
	}
	c->range[c->ranges].start = s->vaddr;
	c->range[c->ranges].end = s->vaddr + s->memsz;
	c->range[c->ranges].flags = flags;
	c->ranges++;
	return true;
}

/*
 * The gate page for a 32-bit Cup, placed below 4 GiB because that is the only place a 32-bit
 * program can call it. A Cup is created before its program is known to be 32-bit, so this is a
 * second step rather than a branch in cup_create: the same pages, the same flags, one address.
 */
bool cup_place_gate32(struct cup *c, const char **err)
{
	const char *dummy = "";
	if (!err)
		err = &dummy;
	if (!c) {
		*err = "no Cup";
		return false;
	}
	uint64_t pages = ((uint64_t)CUP_GATE_SLOTS * CUP_GATE_STRIDE + PAGE_SIZE - 1) / PAGE_SIZE;
	uint64_t bottom = CUP_GATE32_VA;
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	for (uint64_t va = bottom; va < bottom + pages * PAGE_SIZE; va += PAGE_SIZE) {
		uint64_t gp = pmm_alloc_zero(0);
		if (!gp) {
			*err = "out of memory for the gate's entries";
			return false;
		}
		if (!vmm_map_private(&c->space, va, gp, VM_P | VM_U)) {
			*err = "cannot map a gate page below 4 GiB";
			return false;
		}
	}
	c->range[c->ranges].start = bottom;
	c->range[c->ranges].end = bottom + pages * PAGE_SIZE;
	c->range[c->ranges].flags = VM_P | VM_U;
	c->ranges++;
	c->gate_va = bottom;
	c->gate_slots = CUP_GATE_SLOTS;
	c->user32 = true;
	return true;
}

/* One page of stack, just below USER_STACK_TOP, with a hole under it. Shared by the ELF and
 * the PE loader: a Cup's stack is a Cup's stack, whatever kind of program asked for it. */
static bool map_stack(struct cup *c, const char **err)
{
	uint64_t sp_page = USER_STACK_TOP - PAGE_SIZE;
	uint64_t pa = pmm_alloc_zero(0);
	if (!pa) {
		*err = "out of memory for the stack";
		return false;
	}
	if (!vmm_map(&c->space, sp_page, pa, VM_P | VM_U | VM_W | VM_NX)) {
		*err = "cannot map the stack";
		return false;
	}
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	c->range[c->ranges].start = sp_page;
	c->range[c->ranges].end = USER_STACK_TOP;
	c->range[c->ranges].flags = VM_P | VM_U | VM_W | VM_NX;
	c->ranges++;
	/* One page under the stack, for the kernel to hand a program a pointer to its own memory:
	 * glGetString returns a pointer the program dereferences, and kernel memory is not readable
	 * from ring 3. It is mapped read/write, never executable. */
	uint64_t sh_page = USER_STACK_TOP - 2 * PAGE_SIZE;
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	uint64_t sp_pa = pmm_alloc_zero(0);
	if (!sp_pa) {
		*err = "out of memory for the scratch page";
		return false;
	}
	if (!vmm_map(&c->space, sh_page, sp_pa, VM_P | VM_U | VM_W | VM_NX)) {
		*err = "cannot map the scratch page";
		return false;
	}
	c->range[c->ranges].start = sh_page;
	c->range[c->ranges].end = sh_page + PAGE_SIZE;
	c->range[c->ranges].flags = VM_P | VM_U | VM_W | VM_NX;
	c->ranges++;
	c->scratch = sh_page;

	if (!cup_heap_setup(c, sh_page, err))
		return false;

	/* The Win32 gate's entries: one fixed-stride slot per import, read-only and executable in the
	 * program's space, written by the kernel and never by the program. The gate takes the call
	 * number from the RIP a syscall came from, so this page is the thing a program cannot forge:
	 * an entry it did not import has no slot, and a number in a register buys nothing. */
	uint64_t gate_pages = ((uint64_t)CUP_GATE_SLOTS * CUP_GATE_STRIDE + PAGE_SIZE - 1) / PAGE_SIZE;
	/* Where the entries live. A 32-bit program can only call what is below 4 GiB, so a user32
	 * Cup's page goes there instead of under the heap; one address, well clear of the image at
	 * 0x400000 and of the low mappings the loader makes. */
	uint64_t gate_top = c->user32 ? (0x70000000ULL + gate_pages * PAGE_SIZE) : c->heap_base;
	uint64_t gate_bottom = gate_top - gate_pages * PAGE_SIZE;
	for (uint64_t va = gate_bottom; va < gate_top; va += PAGE_SIZE) {
		uint64_t gp = pmm_alloc_zero(0);
		if (!gp) {
			*err = "out of memory for the gate's entries";
			return false;
		}
		if (!vmm_map(&c->space, va, gp, VM_P | VM_U)) {   /* no VM_NX: entries are code */
			*err = "cannot map a gate page";
			return false;
		}
	}
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	c->range[c->ranges].start = gate_bottom;
	c->range[c->ranges].end = gate_top;
	c->range[c->ranges].flags = VM_P | VM_U;
	c->ranges++;
	c->gate_va = gate_bottom;
	c->gate_slots = CUP_GATE_SLOTS;

	return true;
}

/* Map `len` bytes of a file into a Cup at `va`, page by page, reading each page's bytes from the
 * file straight into the frame through the kernel's window on it (pmm_p2v). The kernel holds a
 * mapping and a file handle, never the program's bytes. Eager: every page is mapped and filled
 * before this returns, so nothing depends on a fault handler later - a write into a page that was
 * not there is a fault path nobody designed, and it would be the last bug found. */
bool cup_map_file_range(struct cup *c, int node, uint64_t va, size_t len, const char **err)
{
	const char *dummy = "";
	if (!err)
		err = &dummy;
	if (!c || node < 0 || len == 0 || (va & (PAGE_SIZE - 1))) {
		*err = "not a page-aligned range to map";
		return false;
	}
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	size_t size = vfs_size(node);
	if (len > size)
		len = size;
	uint64_t span = (uint64_t)((len + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1));
	uint64_t end = va + span;
	for (uint64_t a = va; a < end; a += PAGE_SIZE) {
		uint64_t pa = pmm_alloc_zero(0);
		if (!pa) {
			*err = "out of memory while mapping the file";
			return false;
		}
		size_t off = (size_t)(a - va);
		size_t n = len - off;
		if (n > PAGE_SIZE)
			n = PAGE_SIZE;
		if ((size_t)vfs_read(node, off, (void *)pmm_p2v(pa), n) != n) {
			*err = "the file could not be read into the page";
			return false;
		}
		if (!vmm_map(&c->space, a, pa, VM_P | VM_U | VM_W | VM_NX)) {
			*err = "cannot map a file page (address already in use?)";
			return false;
		}
	}
	c->range[c->ranges].start = va;
	c->range[c->ranges].end = end;
	c->range[c->ranges].flags = VM_P | VM_U | VM_W | VM_NX;
	c->ranges++;
	return true;
}

uint64_t cup_scratch(const struct cup *c)
{
	return c ? c->scratch : 0;
}

bool cup_load(struct cup *c, const void *blob, size_t size, const char **err)
{
	struct elf_image img;
	enum elf_err e = elf_parse(blob, size, &img);
	if (e != ELF_OK) {
		*err = elf_err_str(e);
		return false;
	}
	if (img.entry < USER_BASE || img.end > USER_STACK_TOP - PAGE_SIZE) {
		*err = "the program does not fit the Cup's address range";
		return false;
	}
	for (unsigned i = 0; i < img.segments; i++)
		if (!map_segment(c, &img, &img.seg[i], blob, err))
			return false;

	if (!map_stack(c, err))
		return false;
	c->entry = img.entry;
	/* 8, not 16: the program is entered as if by a call, so rsp % 16 == 8 at its first
	 * instruction is what the ABI promises and what any movaps on the stack needs. */
	c->stack_top = USER_STACK_TOP - 8;
	return true;
}

/* The heap: a bookkeeping page the program may read but not write, then the blocks. `top` is the
 * address the heap ends at - the loader passes its scratch page, so the heap sits below it. Both
 * the 64-bit loader and a 32-bit program get their heap from here, so the two cannot drift. */
bool cup_heap_setup(struct cup *c, uint64_t top, const char **err)
{
	uint64_t meta_page = top - PAGE_SIZE;
	uint64_t meta_pa = pmm_alloc_zero(0);
	if (!meta_pa) {
		*err = "out of memory for the heap's bookkeeping";
		return false;
	}
	/* Below 4 GiB the kernel's identity map is in the way, so the page goes in as a private
	 * mapping; above it the space's own tables take it. A 32-bit program's heap is always
	 * below 4 GiB, which is why this is not a detail of one path. */
	bool meta_ok = meta_page < 0x100000000ULL
			       ? vmm_map_private(&c->space, meta_page, meta_pa,
						 VM_P | VM_U | VM_NX)
			       : vmm_map(&c->space, meta_page, meta_pa, VM_P | VM_U | VM_NX);
	if (!meta_ok) {
		*err = "cannot map the heap's bookkeeping page";
		return false;
	}
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	c->range[c->ranges].start = meta_page;
	c->range[c->ranges].end = meta_page + PAGE_SIZE;
	c->range[c->ranges].flags = VM_P | VM_U | VM_NX;      /* read-only: no VM_W */
	c->ranges++;
	c->heap_meta = meta_page;

	uint64_t heap_top = meta_page;
	uint64_t heap_bottom = heap_top - (uint64_t)CUP_HEAP_PAGES * PAGE_SIZE;
	for (uint64_t va = heap_bottom; va < heap_top; va += PAGE_SIZE) {
		uint64_t hp = pmm_alloc_zero(0);
		if (!hp) {
			*err = "out of memory for the heap";
			return false;
		}
		bool hp_ok = va < 0x100000000ULL
				     ? vmm_map_private(&c->space, va, hp,
						       VM_P | VM_U | VM_W | VM_NX)
				     : vmm_map(&c->space, va, hp, VM_P | VM_U | VM_W | VM_NX);
		if (!hp_ok) {
			*err = "cannot map a heap page";
			return false;
		}
	}
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	c->range[c->ranges].start = heap_bottom;
	c->range[c->ranges].end = heap_top;
	c->range[c->ranges].flags = VM_P | VM_U | VM_W | VM_NX;
	c->ranges++;
	c->heap_base = heap_bottom;
	c->heap_size = CUP_HEAP_PAGES * PAGE_SIZE;
	/* The bookkeeping page is the heap's own header: the program may read it, never write it. */
	struct cup_heap *h = vmm_window(&c->space, meta_page, NULL);
	if (!h) {
		*err = "cannot reach the heap's bookkeeping page";
		return false;
	}
	memset(h, 0, sizeof *h);
	h->magic = CUP_HEAP_MAGIC;
	h->size = c->heap_size;
	return true;
}

bool cup_load_pe(struct cup *c, const void *blob, size_t size, const char **err)
{
	struct pe_image img;
	enum pe_err e = pe_parse(&img, blob, size);
	if (e != PE_OK) {
		*err = pe_err_str(e);
		return false;
	}
	struct dll_registry *reg = dll_global();
	if (!reg && !(reg = dll_global_init())) {
		*err = "no DLL registry";
		return false;
	}
	if (c->ranges == CUP_MAX_RANGES) {
		*err = "too many ranges for this Cup";
		return false;
	}
	/* The stack, the scratch page, the heap and the gate's entry page are mapped before the
	 * image, not after: the loader asks the gate for a slot per import while it loads, and a
	 * gate with no page yet would hand back nothing and every import would fail to bind. */
	if (!map_stack(c, err))
		return false;
	struct pe_loaded l;
	enum pe_load_err le = pe_load(&c->space, &img, USER_BASE, reg, true, &l);
	if (le != PE_LOAD_OK) {
		*err = pe_load_err_str(le);
		return false;
	}
	/* The ranges come from the image's own section headers, not from a table written by hand:
	 * .text is present, user and executable, .data and .bss are present, user and writable, and
	 * .rdata is read-only. A range over the whole image with no write in it made every program's
	 * own .data read-only to the gate, so a call that wrote a result back through a pointer
	 * failed as FALSE and read like "no input". Neighbouring sections with the same flags are
	 * merged, so the range list stays short. */
	{
		uint64_t hdr_end = l.base + (uint64_t)img.headers_size;
		if (hdr_end > l.base)
			cup_add_range(c, l.base, hdr_end, VM_P | VM_U | VM_NX);
		for (uint32_t i = 0; i < img.section_count; i++) {
			const struct pe_section *sec = &img.sec[i];
			uint32_t mem = sec->vsize > sec->raw_size ? sec->vsize : sec->raw_size;
			if (mem == 0)
				continue;
			uint64_t start = l.base + (sec->rva & ~(PAGE_SIZE - 1));
			uint64_t end = l.base + (uint64_t)sec->rva + mem;
			end = (end + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
			uint64_t flags = VM_P | VM_U;
			if (sec->chars & PE_SCN_MEM_WRITE)
				flags |= VM_W;
			if (!(sec->chars & PE_SCN_MEM_EXECUTE))
				flags |= VM_NX;
			if (c->ranges && c->range[c->ranges - 1].end == start &&
			    c->range[c->ranges - 1].flags == flags) {
				c->range[c->ranges - 1].end = end;
				continue;
			}
			if (!cup_add_range(c, start, end, flags)) {
				*err = "too many ranges for this Cup's image";
				return false;
			}
		}
	}
	c->image_base = l.base;
	c->entry = l.base + img.entry_rva;
	c->stack_top = USER_STACK_TOP - 8;
	return true;
}

/* ---------------------------------------------------------------- entering ring 3 */
static void enter_user(uint64_t rip, uint64_t rsp) __attribute__((noreturn));
static void enter_user(uint64_t rip, uint64_t rsp)
{
	__asm__ volatile(
		"movw %[uds], %%ax\n\t"
		"movw %%ax, %%ds\n\t"
		"movw %%ax, %%es\n\t"
		"pushq %[uss]\n\t"
		"pushq %[usp]\n\t"
		"pushq %[rfl]\n\t"
		"pushq %[ucs]\n\t"
		"pushq %[rip]\n\t"
		"iretq"
		:
		: [uds] "r"((uint16_t)SEL_USER_DS3), [uss] "r"((uint64_t)SEL_USER_DS3),
		  [usp] "r"(rsp), [rfl] "r"(0x202ULL), [ucs] "r"((uint64_t)SEL_USER_CS64_3), [rip] "r"(rip)
		: "rax", "memory");
	__builtin_unreachable();
}

/* The same iretq, to the 32-bit user code segment: a Cup whose image is PE32 runs here, and the
 * CPU enters compatibility mode with CS.L=0. iretq in long mode pops a 64-bit frame whatever the
 * target, and the CPU then truncates the RIP and RSP it loads to 32 bits, which is what a 32-bit
 * program's addresses are. */
static void enter_user32(uint64_t rip, uint64_t rsp) __attribute__((noreturn));
static void enter_user32(uint64_t rip, uint64_t rsp)
{
	__asm__ volatile(
		"movw %[uds], %%ax\n\t"
		"movw %%ax, %%ds\n\t"
		"movw %%ax, %%es\n\t"
		"pushq %[uss]\n\t"
		"pushq %[usp]\n\t"
		"pushq %[rfl]\n\t"
		"pushq %[ucs]\n\t"
		"pushq %[rip]\n\t"
		"iretq"
		:
		: [uds] "r"((uint16_t)SEL_USER_DS3), [uss] "r"((uint64_t)SEL_USER_DS3),
		  [usp] "r"(rsp), [rfl] "r"(0x202ULL), [ucs] "r"((uint64_t)SEL_USER_CS32_3),
		  [rip] "r"(rip)
		: "rax", "memory");
	__builtin_unreachable();
}

static void cup_thread_main(void *arg)
{
	struct cup *c = arg;
	cup_set_current(c);
	vmm_activate(&c->space);
	/*
	 * Every way into ring 3 sets the stacks an interrupt or a syscall from ring 3 will land on.
	 * sched_on_switch does this on a context switch, but a Cup thread's first entry into ring 3
	 * happens on the path that created it, with no switch in between: without this, the first
	 * syscall lands on whatever stack the last switched-in thread left in the MSRs - another
	 * thread's, which is a bug about stacks rather than about the program that found it.
	 */
	extern void tss_set_rsp0(uint64_t top);     /* arch/x86_64/gdt.c */
	extern uint64_t tss_get_rsp0(void);
	struct thread *self = sched_current();
	if (self) {
		tss_set_rsp0(self->kstack_top);
		syscall_set_kernel_stack(self->kstack_top);
		/* The check, not the promise: read both back before the first entry into ring 3 and
		 * say so in the boot log. If they ever disagree, the next syscall lands on a stack
		 * that is not this thread's, and the failure would look like a broken program. */
		static bool stacks_checked;
		if (!stacks_checked) {
			uint64_t a = tss_get_rsp0(), b = syscall_get_kernel_stack();
			stacks_checked = true;
			if (a == b && a == self->kstack_top)
				kprintf("[ ok ] ring 3 stacks: tss rsp0 and the syscall stack are both "
					"0x%llx, this thread's kernel stack top\n",
					(unsigned long long)a);
			else
				kprintf("[fail] ring 3 stacks disagree: tss rsp0 0x%llx, syscall stack "
					"0x%llx, thread kstack_top 0x%llx\n",
					(unsigned long long)a, (unsigned long long)b,
					(unsigned long long)self->kstack_top);
		}
	}
	static unsigned probe_entries;
	if (probe_entries < 6) {
		probe_entries++;
		if (kernel_debug) {
			kernel_probe_lines++;
			kprintf("[probe] cup %u entering ring 3: rip 0x%llx rsp 0x%llx\n", c->id,
				(unsigned long long)c->entry, (unsigned long long)c->stack_top);
		}
	}
	/* What is actually mapped where the program is about to start, not what the file on disk
	 * says. The identity map makes the physical page readable here. */
	{
		uint64_t pa = 0, fl = 0;
		if (vmm_translate(&c->space, c->entry & ~0xFFFULL, &pa, &fl)) {
			const uint8_t *b = (const uint8_t *)(uintptr_t)(pa + (c->entry & 0xFFF));
			if (kernel_debug) {
				kernel_probe_lines++;
				kprintf("[probe] entry bytes at 0x%llx: %02x %02x %02x %02x %02x %02x %02x %02x "
					"%02x %02x %02x %02x %02x %02x %02x %02x\n",
					(unsigned long long)c->entry, b[0], b[1], b[2], b[3], b[4],
					b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14],
					b[15]);
			}
		} else if (kernel_debug) {
			kernel_probe_lines++;
			kprintf("[probe] entry page 0x%llx is not mapped in this Cup\n",
				(unsigned long long)c->entry);
		}
	}
	if (c->user32)
		enter_user32(c->entry, c->stack_top);
	enter_user(c->entry, c->stack_top);
}

bool cup_post(struct cup *c, const struct msg *m)
{
	if (!c || !m)
		return false;
	if (!msgq_push(&c->msgs, m))
		return false;
	if (c->waiting_msg) {
		c->waiting_msg = false;
		if (c->thread)
			sched_wake(c->thread);
	}
	return true;
}

bool cup_wait_msg(struct cup *c, struct msg *out)
{
	if (!c)
		return false;
	for (;;) {
		if (msgq_pop(&c->msgs, out))
			return true;
		if (!c->thread)
			return false;           /* the Cup is going away under us */
		c->waiting_msg = true;
		sched_block();
	}
}

struct cup *cup_by_id(uint32_t id)
{
	return (live && live->id == id) ? live : NULL;
}

void cup_start(struct cup *c)
{
	struct thread *t = thread_create_raw(c->name, THREAD_USER);
	if (!t)
		kpanic("cup: no memory for the Cup's thread");
	t->cup = c;
	t->fn = cup_thread_main;
	t->arg = c;
	c->thread = t;
	live = c;
	sched_ready(t);
}

bool cup_running(const struct cup *c)
{
	return c && c->thread != NULL;
}

/*
 * The Cup's heap. First fit over the block table, then the bump pointer; a free names the block's
 * own start and nothing else, so a pointer into the middle of a block, a pointer to something
 * another heap gave out, and a pointer the program invented are all refused the same way rather
 * than trusted. No coalescing yet: a program that allocates and frees in a loop of many sizes
 * will eventually need the table, and running out is reported as 0 rather than as a wrong address.
 */
uint64_t cup_heap_alloc(struct cup *c, size_t n, bool zero)
{
	if (!c || !c->heap_meta || n == 0)
		n = n ? n : 1;
	if (!c || !c->heap_meta)
		return 0;
	size_t want = (n + 15u) & ~(size_t)15u;
	struct cup_heap *h = vmm_window(&c->space, c->heap_meta, NULL);
	if (!h || h->magic != CUP_HEAP_MAGIC || want > h->size)
		return 0;
	uint64_t off = 0;
	bool found = false;
	for (uint32_t i = 0; i < h->entries; i++) {
		struct cup_heap_block *b = &h->blocks[i];
		if (!b->used && b->magic == CUP_HEAP_BLOCK_MAGIC && b->size >= want) {
			off = b->off;
			b->used = 1;
			found = true;
			break;
		}
	}
	if (!found) {
		if (h->entries == CUP_HEAP_MAX_BLOCKS || h->bump + want > h->size)
			return 0;
		struct cup_heap_block *b = &h->blocks[h->entries++];
		b->off = h->bump;
		b->size = (uint32_t)want;
		b->used = 1;
		b->magic = CUP_HEAP_BLOCK_MAGIC;
		off = h->bump;
		h->bump += (uint32_t)want;
	}
	h->live++;
	uint64_t va = c->heap_base + off;
	if (zero) {
		void *p = vmm_window(&c->space, va, NULL);
		if (p)
			memset(p, 0, want);
	}
	return va;
}

bool cup_heap_free(struct cup *c, uint64_t va)
{
	if (!c || !c->heap_meta || va < c->heap_base)
		return false;
	struct cup_heap *h = vmm_window(&c->space, c->heap_meta, NULL);
	if (!h || h->magic != CUP_HEAP_MAGIC)
		return false;
	uint64_t off = va - c->heap_base;
	for (uint32_t i = 0; i < h->entries; i++) {
		struct cup_heap_block *b = &h->blocks[i];
		if (b->off == off && b->magic == CUP_HEAP_BLOCK_MAGIC) {
			if (!b->used) {
				h->refused++;
				return false;      /* a double free is not a free */
			}
			b->used = 0;
			if (h->live)
				h->live--;
			return true;
		}
	}
	h->refused++;                      /* not this heap's block: say so, do not free it */
	return false;
}

size_t cup_heap_size_of(struct cup *c, uint64_t va)
{
	if (!c || !c->heap_meta || va < c->heap_base)
		return 0;
	struct cup_heap *h = vmm_window(&c->space, c->heap_meta, NULL);
	if (!h || h->magic != CUP_HEAP_MAGIC)
		return 0;
	uint64_t off = va - c->heap_base;
	for (uint32_t i = 0; i < h->entries; i++)
		if (h->blocks[i].off == off && h->blocks[i].used &&
		    h->blocks[i].magic == CUP_HEAP_BLOCK_MAGIC)
			return h->blocks[i].size;
	return 0;
}

uint32_t cup_heap_refused(struct cup *c)
{
	struct cup_heap *h = c ? vmm_window(&c->space, c->heap_meta, NULL) : NULL;
	return h && h->magic == CUP_HEAP_MAGIC ? h->refused : 0;
}

/*
 * Put bytes into the Cup's own scratch page and return the address the program can use.
 *
 * This is the only way a gate call may hand a program a pointer: the value has to be an address in
 * that Cup's space, because ring 3 cannot read kernel memory. Windows keeps such values - the
 * command line, the environment block, the startup info - for the life of the process, so they are
 * handed out from a page that lives exactly that long rather than from a buffer per call.
 */
uint64_t cup_scratch_put(struct cup *c, const void *src, size_t len, size_t align)
{
	if (!c || !c->scratch || !src || len == 0 || len > PAGE_SIZE)
		return 0;
	if (align < 1)
		align = 1;
	size_t off = (size_t)((c->scratch_used + align - 1) / align) * align;
	if (off + len > PAGE_SIZE)
		return 0;
	size_t avail = 0;
	void *w = vmm_window(&c->space, c->scratch + off, &avail);
	if (!w || avail < len)
		return 0;
	memcpy(w, src, len);
	c->scratch_used = (uint32_t)(off + len);
	return c->scratch + off;
}

/* Wait for a Cup somebody else started. cup_run() is start-and-wait; this is the wait half on its
 * own, for a caller that started the Cup through another path (the .exe loader does). Without the
 * boot_waiter registration the caller blocks with nothing left to wake it: the Cup exits, and the
 * kernel spins in the idle loop forever. That is exactly what a bare "while (cup_running()) 
 * sched_block()" did. */
void cup_wait(struct cup *c)
{
	if (!c)
		return;
	boot_waiter = sched_current();
	while (c->thread)
		sched_block();
	boot_waiter = NULL;
}

void cup_run(struct cup *c)
{
	cup_start(c);

	/* The caller waits here; the Cup wakes it when it exits. The loop matters: a wake that
	 * arrives before we block makes the block a no-op, and returning early would leave the
	 * Cup running while the caller carried on. */
	boot_waiter = sched_current();
	while (c->thread)
		sched_block();
}

/* Shared tail: the Cup is gone, so wake whoever waits for it and leave this thread for
 * good. Called from a Spark exit and from a fault in ring 3. */
/* The GUI's console, when this build has one: a Cup that dies holding the screen gives it
 * back, so a crashed shell leaves a working desktop rather than a blank screen. */
extern void sparkgui_console_drop(uint32_t owner) __attribute__((weak));

static void cup_teardown(void) __attribute__((noreturn));
static void cup_teardown(void)
{
	if (current && sparkgui_console_drop)
		sparkgui_console_drop(current->id);
	if (live == current)
		live = NULL;
	current = NULL;
	if (boot_waiter) {
		sched_wake(boot_waiter);
		boot_waiter = NULL;
	}
	sched_exit_current();
}

static uint32_t last_fault_vector;
static uint64_t last_fault_error, last_fault_rip, last_fault_cr2, last_fault_cs;

uint64_t cup_last_fault_cs(void)
{
	return last_fault_cs;
}

void cup_last_fault(uint32_t *vector, uint64_t *error, uint64_t *rip, uint64_t *cr2)
{
	if (vector) *vector = last_fault_vector;
	if (error) *error = last_fault_error;
	if (rip) *rip = last_fault_rip;
	if (cr2) *cr2 = last_fault_cr2;
}

void cup_kill(unsigned vector, uint64_t error, uint64_t rip, uint64_t cr2, uint64_t rsp,
	      uint64_t cs)
{
	struct cup *c = cup_current();
	last_fault_vector = vector;
	last_fault_error = error;
	last_fault_rip = rip;
	last_fault_cr2 = cr2;
	last_fault_cs = cs;
	console_set_color(COL_WARN, COL_BG);
	if (vector == 14)
		kprintf("[fail] Cup '%s' faulted: %s at rip 0x%llx, address 0x%llx, error 0x%llx. "
			"The Cup is gone; the kernel carries on.\n",
			c ? c->name : "?", exception_name(vector), (unsigned long long)rip,
			(unsigned long long)cr2, (unsigned long long)error);
	else
		kprintf("[fail] Cup '%s' faulted: %s at rip 0x%llx, error 0x%llx, cs 0x%llx (%s). "
			"The Cup is gone; the kernel carries on.\n",
			c ? c->name : "?", exception_name(vector), (unsigned long long)rip,
			(unsigned long long)error, (unsigned long long)cs,
			(cs == SEL_USER_CS32_3) ? "32-bit" : (cs == SEL_USER_CS64_3) ? "64-bit" : "?");
	/* What a fault at ring 3 needs to be readable: where the program was told its stack was,
	 * what the page it touched actually is, and what memory the Cup was given at all. A fault
	 * address alone names the symptom; these three name the cause. */
	if (vector == 14) {
		extern uint64_t tss_get_rsp0(void);
		kprintf("  [cup] faulting rsp 0x%llx, entry 0x%llx, initial stack top 0x%llx\n",
			(unsigned long long)rsp, (unsigned long long)(c ? c->entry : 0),
			(unsigned long long)(c ? c->stack_top : 0));
		kprintf("  [cup] stacks at fault: tss rsp0 0x%llx, syscall stack 0x%llx\n",
			(unsigned long long)tss_get_rsp0(),
			(unsigned long long)syscall_get_kernel_stack());
		uint64_t pa = 0, flags = 0;
		if (c && vmm_translate(&c->space, cr2 & ~0xFFFULL, &pa, &flags))
			kprintf("  [cup] page 0x%llx -> 0x%llx: %s%s%s%s\n",
				(unsigned long long)(cr2 & ~0xFFFULL), (unsigned long long)pa,
				(flags & VM_P) ? "present " : "not-present ",
				(flags & VM_W) ? "writable " : "read-only ",
				(flags & VM_U) ? "user " : "supervisor-only ",
				(flags & VM_NX) ? "nx" : "executable");
		else
			kprintf("  [cup] page 0x%llx: not mapped in this Cup\n",
				(unsigned long long)(cr2 & ~0xFFFULL));
		if (c)
			for (unsigned i = 0; i < c->ranges; i++)
				kprintf("  [cup] map 0x%llx-0x%llx %s%s%s%s\n",
					(unsigned long long)c->range[i].start,
					(unsigned long long)c->range[i].end,
					(c->range[i].flags & VM_P) ? "present " : "not-present ",
					(c->range[i].flags & VM_W) ? "writable " : "read-only ",
					(c->range[i].flags & VM_U) ? "user " : "supervisor-only ",
					(c->range[i].flags & VM_NX) ? "nx" : "executable");
	}
	console_set_color(COL_FG, COL_BG);
	if (c) {
		c->thread = NULL;
		c->exited = true;
		c->faulted = true;
	}
	cup_teardown();
}

/* The id of the Cup that is live, or 0 when none is. */
uint32_t cup_live_id(void) { return live ? live->id : 0; }

bool cup_request_kill(uint32_t id)
{
	if (!live || live->id != id || live->exited || live->faulted)
		return false;
	live->kill_pending = true;
	return true;
}

bool cup_kill_pending(void) { return current && current->kill_pending; }

/*
 * The kill itself. It runs in the Cup's own thread context - the interrupt dispatcher calls it on
 * the next tick after the request - and leaves through cup_teardown, which is the same path a
 * fault takes: the console and any windows go back, the boot waiter is woken, and the thread is
 * exited by the scheduler. Nothing is leaked by killing rather than exiting.
 */
void cup_kill_deliberate(void)
{
	struct cup *c = cup_current();
	if (!c)
		sched_exit_current();
	c->thread = NULL;
	c->exited = true;
	c->faulted = false;
	c->exit_code = CUP_KILLED;
	console_set_color(COL_WARN, COL_BG);
	kprintf("[warn] Cup '%s' was killed: it did not stop when asked, so the kernel stopped it. "
		"Its windows and console are back.\n", c->name);
	console_set_color(COL_FG, COL_BG);
	cup_teardown();
}

void cup_exit(int64_t code)
{
	struct cup *c = cup_current();
	if (c) {
		console_set_color(COL_GOOD, COL_BG);
		kprintf("[ ok ] Cup '%s' exited (code %lld), %llu Spark calls: %llu routed, %llu synthesized, %llu denied\n",
			c->name, (long long)code, (unsigned long long)c->calls,
			(unsigned long long)c->routed, (unsigned long long)c->synthesized,
			(unsigned long long)c->denied);
		console_set_color(COL_FG, COL_BG);
		c->thread = NULL;
		c->exited = true;
		c->exit_code = code;
	}
	cup_teardown();
}

/* Called by the scheduler on every thread switch: a user thread runs in its Cup's space,
 * everything else in the kernel's. */
void cup_switch_space(struct thread *next)
{
	if (next && next->kind == THREAD_USER && next->cup)
		vmm_activate(&next->cup->space);
	else if (vmm_kernel_space())
		vmm_activate(vmm_kernel_space());
}

