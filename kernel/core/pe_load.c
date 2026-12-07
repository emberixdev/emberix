/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include <emberix/spark.h>
#include "../mm/pmm.h"
#include "pe_load.h"

/* The thunk forms. A comment on each says exactly what the bytes do. */
#define THUNK_ROUTE_LEN 18
#define THUNK_SYNTH_LEN 36
#define THUNK_DENY_LEN  6

const char *pe_load_err_str(enum pe_load_err e)
{
	switch (e) {
	case PE_LOAD_OK: return "ok";
	case PE_LOAD_E_IMAGE: return "the image is malformed";
	case PE_LOAD_E_BASE: return "unusable load address";
	case PE_LOAD_E_MEMORY: return "out of memory";
	case PE_LOAD_E_MAP: return "the page tables refused a mapping";
	case PE_LOAD_E_WX: return "a section is both writable and executable";
	case PE_LOAD_E_RELOC: return "relocation failure";
	case PE_LOAD_E_IMPORT: return "a library it imports is not available";
	case PE_LOAD_E_PROC: return "an exported function it imports does not exist";
	case PE_LOAD_E_THUNKS: return "too many imports for the thunk page";
	case PE_LOAD_E_OVERFLOW: return "the image does not fit its address space";
	}
	return "?";
}

uint32_t pe_load_win_error(enum pe_load_err e)
{
	switch (e) {
	case PE_LOAD_OK: return 0;
	case PE_LOAD_E_PROC: return DLL_WIN_PROC_NOT_FOUND;      /* 127 */
	case PE_LOAD_E_IMAGE: return DLL_WIN_BAD_EXE_FORMAT;     /* 193 */
	case PE_LOAD_E_RELOC: return DLL_WIN_BAD_EXE_FORMAT;
	case PE_LOAD_E_WX: return DLL_WIN_BAD_EXE_FORMAT;
	default: break;
	}
	return DLL_WIN_MOD_NOT_FOUND;                            /* 126 */
}

/* ---------- reading and writing a mapped range, through the kernel's alias ---------- */
static bool span_ok(uint64_t va, size_t n)
{
	return va + n > va;
}

static bool put_bytes(struct vmm_space *s, uint64_t va, const void *src, size_t n)
{
	const uint8_t *p = (const uint8_t *)src;
	while (n > 0) {
		uint64_t pa = 0, fl = 0;
		if (!vmm_translate(s, va, &pa, &fl))
			return false;
		size_t in_page = (size_t)(PAGE_SIZE - (va & (PAGE_SIZE - 1)));
		size_t chunk = n < in_page ? n : in_page;
		memcpy(pmm_p2v(pa), p, chunk);
		va += chunk;
		p += chunk;
		n -= chunk;
	}
	return true;
}

static bool get_bytes(struct vmm_space *s, uint64_t va, void *dst, size_t n)
{
	uint8_t *p = (uint8_t *)dst;
	while (n > 0) {
		uint64_t pa = 0, fl = 0;
		if (!vmm_translate(s, va, &pa, &fl))
			return false;
		size_t in_page = (size_t)(PAGE_SIZE - (va & (PAGE_SIZE - 1)));
		size_t chunk = n < in_page ? n : in_page;
		memcpy(p, pmm_p2v(pa), chunk);
		va += chunk;
		p += chunk;
		n -= chunk;
	}
	return true;
}

static uint64_t align_up(uint64_t v, uint64_t a)
{
	return (v + a - 1) & ~(a - 1);
}

size_t (*pe_stub_hook)(const char *module, size_t mod_len, const char *fn, size_t fn_len,
		       uint8_t *code, size_t cap);

uint64_t (*pe_gate_hook)(const char *module, size_t mod_len, const char *fn, size_t fn_len);

/* ---------- thunks ---------- */
static void put32(uint8_t *b, uint32_t v)
{
	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
	b[2] = (uint8_t)(v >> 16);
	b[3] = (uint8_t)(v >> 24);
}

static void put64(uint8_t *b, uint64_t v)
{
	put32(b, (uint32_t)v);
	put32(b + 4, (uint32_t)(v >> 32));
}

/*
 * Win64 passes arguments in rcx, rdx, r8, r9; Spark takes them in rdi, rsi, rdx, r10 and the
 * call number in rax. rdi and rsi are non-volatile in Win64, so they are saved around the
 * call; rcx and r11 are clobbered by syscall itself and are volatile anyway.
 */
static size_t make_route_thunk(uint8_t *b, unsigned spark_id)
{
	size_t n = 0;
	b[n++] = 0x57;                                    /* push rdi */
	b[n++] = 0x56;                                    /* push rsi */
	b[n++] = 0x48; b[n++] = 0x89; b[n++] = 0xCF;      /* mov  rdi, rcx */
	b[n++] = 0x48; b[n++] = 0x89; b[n++] = 0xD6;      /* mov  rsi, rdx */
	b[n++] = 0x4D; b[n++] = 0x89; b[n++] = 0xCA;      /* mov  r10, r9 */
	b[n++] = 0x4C; b[n++] = 0x89; b[n++] = 0xC2;      /* mov  rdx, r8 */
	b[n++] = 0xB8;                                    /* mov  eax, id */
	put32(b + n, spark_id);
	n += 4;
	b[n++] = 0x0F; b[n++] = 0x05;                     /* syscall */
	b[n++] = 0x5E;                                    /* pop  rsi */
	b[n++] = 0x5F;                                    /* pop  rdi */
	b[n++] = 0xC3;                                    /* ret */
	return n;
}

/* A synthesized call: rax carries the synthesize selector with the name length, rdi the name. */
static size_t make_synth_thunk(uint8_t *b, uint64_t provider_va, size_t name_len)
{
	size_t n = 0;
	b[n++] = 0x57;                                    /* push rdi */
	b[n++] = 0x48; b[n++] = 0xB8;                     /* mov  rax, selector */
	put64(b + n, (1ULL << 62) | (uint64_t)name_len);
	n += 8;
	b[n++] = 0x48; b[n++] = 0xBF;                     /* mov  rdi, provider name */
	put64(b + n, provider_va);
	n += 8;
	b[n++] = 0x0F; b[n++] = 0x05;                     /* syscall */
	b[n++] = 0x5F;                                    /* pop  rdi */
	b[n++] = 0xC3;                                    /* ret */
	return n;
}

/* A refused call: the program gets the refusal code and nothing happens. */
static size_t make_deny_thunk(uint8_t *b, uint32_t code)
{
	size_t n = 0;
	b[n++] = 0xB8;                                    /* mov eax, code */
	put32(b + n, code);
	n += 4;
	b[n++] = 0xC3;                                    /* ret */
	return n;
}

/* ---------- page flags ---------- */
struct page_perm {
	bool covered, writable, executable;
};

static struct page_perm page_perm(const struct pe_image *img, uint32_t rva, uint32_t thunk_rva)
{
	struct page_perm p = { false, false, false };
	if (rva < img->headers_size)
		p.covered = true;
	if (rva >= thunk_rva)
		p.covered = true;                          /* the thunk page */
	for (uint32_t i = 0; i < img->section_count; i++) {
		const struct pe_section *s = &img->sec[i];
		uint32_t mem = s->vsize > s->raw_size ? s->vsize : s->raw_size;
		if (mem == 0)
			continue;
		if (rva + PAGE_SIZE <= s->rva || rva >= s->rva + mem)
			continue;
		p.covered = true;
		if (s->chars & PE_SCN_MEM_WRITE)
			p.writable = true;
		if (s->chars & PE_SCN_MEM_EXECUTE)
			p.executable = true;
	}
	if (rva >= thunk_rva) {
		p.executable = true;                       /* thunks are code */
		p.writable = false;
	}
	return p;
}

/* ---------- relocations ---------- */
/* The last relocation type the loader refused, so a caller can name the number instead of saying
 * only "the relocation pass failed". A type nobody applies is an address that would be wrong
 * later, in a program that has no way to say so. */
static unsigned last_reloc_type;
unsigned pe_load_last_reloc_type(void) { return last_reloc_type; }

static enum pe_load_err apply_relocs(struct vmm_space *space, const struct pe_image *img,
                                     uint64_t base, uint32_t *count)
{
	uint32_t sz = 0;
	uint32_t off = pe_dir_off(img, PE_DIR_BASERELOC, &sz);
	int64_t delta = (int64_t)(base - img->image_base);
	*count = 0;
	if (off == PE_OFF_NONE || sz == 0)
		return delta == 0 ? PE_LOAD_OK : PE_LOAD_E_RELOC;

	uint32_t used = 0;
	while ((uint64_t)used + 8 <= sz) {
		uint32_t page_rva, block;
		uint8_t hdr[8];
		if ((uint64_t)off + used + 8 > img->size)
			return PE_LOAD_E_RELOC;
		memcpy(hdr, img->data + off + used, 8);
		page_rva = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) | ((uint32_t)hdr[2] << 16) |
			   ((uint32_t)hdr[3] << 24);
		block = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) | ((uint32_t)hdr[6] << 16) |
			((uint32_t)hdr[7] << 24);
		if (block < 8 || (block & 1) || (uint64_t)used + block > sz)
			return PE_LOAD_E_RELOC;
		uint32_t entries = (block - 8) / 2;
		for (uint32_t i = 0; i < entries; i++) {
			uint64_t at = (uint64_t)off + used + 8 + (uint64_t)i * 2;
			if (at + 2 > img->size)
				return PE_LOAD_E_RELOC;
			uint16_t e = (uint16_t)(img->data[at] | (img->data[at + 1] << 8));
			unsigned type = (unsigned)(e >> 12);
			uint32_t target = page_rva + (e & 0xFFF);
			if (type == 0)
				continue;                  /* ABSOLUTE: padding */
			/* The width is the image's, not the kernel's: a PE32 fixes up a 32-bit field
			 * with HIGHLOW and a PE32+ fixes up a 64-bit one with DIR64. A type that
			 * belongs to the other width is refused like any other, because applying it
			 * here would write the wrong number of bytes over a program's data. */
			uint64_t va = base + target;
			if (type == 3 && img->pe32) {
				uint32_t v32 = 0;
				if (!get_bytes(space, va, &v32, 4))
					return PE_LOAD_E_RELOC;
				v32 = (uint32_t)(v32 + (uint32_t)delta);
				if (!put_bytes(space, va, &v32, 4))
					return PE_LOAD_E_RELOC;
				(*count)++;
				continue;
			}
			if (type == 10 && !img->pe32) {
				uint64_t v = 0;
				if (!get_bytes(space, va, &v, 8))
					return PE_LOAD_E_RELOC;
				v = v + (uint64_t)delta;   /* unsigned: a wrapping add is the defined meaning, signed overflow is not */
				if (!put_bytes(space, va, &v, 8))
					return PE_LOAD_E_RELOC;
				(*count)++;
				continue;
			}
			last_reloc_type = type;
			return PE_LOAD_E_RELOC;
		}
		used += block;
	}
	return PE_LOAD_OK;
}

/* ---------- imports ---------- */
struct import_ctx {
	struct vmm_space *space;
	struct dll_registry *reg;
	const struct pe_image *img;
	struct pe_loaded *out;
	uint64_t thunk_va;
	uint32_t thunk_used;
	uint64_t thunk_end;
};

static enum pe_load_err add_thunk(struct import_ctx *c, const struct apimap_result *r,
                                  const char *module, const char *name, size_t name_len,
                                  uint64_t *thunk_out)
{
	uint8_t code[THUNK_SYNTH_LEN + 64];
	size_t n = 0;
	switch (r->action) {
	case APIMAP_ROUTE: {
		unsigned id = (unsigned)(r->spark - spark_calls) + 1;
		n = make_route_thunk(code, id);
		break;
	}
	case APIMAP_SYNTH: {
		/*
		 * The provider's name lives in the thunk page too, growing down from the top so
		 * the code grows up from the bottom and the two cannot meet unnoticed.
		 */
		if (r->detail_len == 0 || r->detail_len > 32)
			return PE_LOAD_E_THUNKS;
		uint64_t name_va = c->thunk_end - (uint64_t)r->detail_len - 1;
		if (c->thunk_used + THUNK_SYNTH_LEN > name_va - c->thunk_va)
			return PE_LOAD_E_THUNKS;
		if (!put_bytes(c->space, name_va, r->detail, r->detail_len))
			return PE_LOAD_E_MAP;
		uint8_t nul = 0;
		if (!put_bytes(c->space, name_va + r->detail_len, &nul, 1))
			return PE_LOAD_E_MAP;
		c->thunk_end = name_va;
		n = make_synth_thunk(code, name_va, r->detail_len);
		break;
	}
	default:
		n = make_deny_thunk(code, (uint32_t)SPARK_E_PROHIBITED);
		c->out->denied_imports++;
		break;
	}
	(void)module;
	(void)name;
	(void)name_len;
	if (c->thunk_used + n > (uint32_t)(c->thunk_end - c->thunk_va))
		return PE_LOAD_E_THUNKS;
	*thunk_out = c->thunk_va + c->thunk_used;
	if (!put_bytes(c->space, *thunk_out, code, n))
		return PE_LOAD_E_MAP;
	c->thunk_used += (uint32_t)n;
	c->out->thunks++;
	return PE_LOAD_OK;
}

/* One IAT slot, at the image's width. A 32-bit slot that cannot hold the address is a refusal,
 * not a truncation: a truncated pointer is a call through the wrong address later, in a program
 * that cannot say so. */
static enum pe_load_err put_slot(struct import_ctx *c, uint32_t rva, uint64_t value)
{
	if (c->img->pe32) {
		if ((value >> 32) != 0)
			return PE_LOAD_E_THUNKS;
		uint32_t v32 = (uint32_t)value;
		return put_bytes(c->space, c->out->base + rva, &v32, 4) ? PE_LOAD_OK
								       : PE_LOAD_E_MAP;
	}
	return put_bytes(c->space, c->out->base + rva, &value, 8) ? PE_LOAD_OK : PE_LOAD_E_MAP;
}

static enum pe_load_err do_imports(struct import_ctx *c)
{
	uint32_t sz = 0;
	uint32_t off = pe_dir_off(c->img, PE_DIR_IMPORT, &sz);
	if (off == PE_OFF_NONE || sz < 20)
		return PE_LOAD_OK;

	for (uint32_t d = 0; off + d * 20 + 20 <= off + sz; d++) {
		const uint8_t *desc = c->img->data + off + d * 20;
		uint32_t oft = (uint32_t)desc[0] | ((uint32_t)desc[1] << 8) |
			       ((uint32_t)desc[2] << 16) | ((uint32_t)desc[3] << 24);
		uint32_t name_rva = (uint32_t)desc[12] | ((uint32_t)desc[13] << 8) |
				    ((uint32_t)desc[14] << 16) | ((uint32_t)desc[15] << 24);
		uint32_t ft = (uint32_t)desc[16] | ((uint32_t)desc[17] << 8) |
			      ((uint32_t)desc[18] << 16) | ((uint32_t)desc[19] << 24);
		if (oft == 0 && name_rva == 0 && ft == 0)
			break;                                  /* the terminator */
		if (name_rva == 0 || ft == 0)
			return PE_LOAD_E_IMAGE;

		uint32_t noff = pe_rva_to_off(c->img, name_rva, 1);
		if (noff == PE_OFF_NONE)
			return PE_LOAD_E_IMAGE;
		const char *module = (const char *)(c->img->data + noff);
		size_t mod_len = 0;
		while (noff + mod_len < c->img->size && mod_len < 260 && module[mod_len])
			mod_len++;
		if (mod_len == 0 || mod_len >= 260)
			return PE_LOAD_E_IMAGE;

		uint32_t lookup = oft ? oft : ft;
		/* The stride and the entry width are the image's: a PE32's thunk table holds
		 * four-byte entries, and reading it eight bytes at a time would take two imports
		 * for one and lose the second. */
		unsigned iw = c->img->pe32 ? 4u : 8u;
		for (uint32_t i = 0;; i++) {
			uint8_t th[8];
			uint32_t toff = pe_rva_to_off(c->img, lookup + i * iw, iw);
			if (toff == PE_OFF_NONE)
				return PE_LOAD_E_IMAGE;
			memcpy(th, c->img->data + toff, iw);
			uint64_t entry = 0;
			for (unsigned k = 0; k < iw; k++)
				entry |= (uint64_t)th[k] << (8 * k);
			if (entry == 0)
				break;
			struct apimap_result r;
			enum dll_status st;
			const char *fname = NULL;
			size_t fname_len = 0;
			char ordinal_name[16];
			if (entry & (iw == 4 ? 0x80000000ull : 0x8000000000000000ull)) {
				/*
				 * Imported by ordinal. A Lua module is a table of names, not an
				 * ordinal space, so this is refused by name rather than guessed at:
				 * the program is told the export does not exist.
				 */
				uint32_t ord = (uint32_t)(entry & 0xFFFF);
				unsigned k = 0;
				const char *pre = "ordinal ";
				for (; pre[k]; k++)
					ordinal_name[k] = pre[k];
				char digits[8];
				unsigned nd = 0;
				do {
					digits[nd++] = (char)('0' + ord % 10);
					ord /= 10;
				} while (ord && nd < sizeof(digits));
				while (nd > 0)
					ordinal_name[k++] = digits[--nd];
				ordinal_name[k] = '\0';
				fname = ordinal_name;
				fname_len = k;
				st = DLL_E_PROC_NOT_FOUND;
			} else {
				uint32_t hoff = pe_rva_to_off(c->img, (uint32_t)entry, 1);
				if (hoff == PE_OFF_NONE)
					return PE_LOAD_E_IMAGE;
				fname = (const char *)(c->img->data + hoff + 2); /* skip the hint */
				while (hoff + 2 + fname_len < c->img->size && fname_len < 512 &&
				       fname[fname_len])
					fname_len++;
				/* the Win32 gate's own entry for this import wins over the registry:
				 * the IAT gets the address of a fixed-stride slot in the gate's page,
				 * which the kernel wrote and the program cannot write */
				if (pe_gate_hook) {
					uint64_t gva = pe_gate_hook(module, mod_len, fname, fname_len);
					if (gva) {
						enum pe_load_err ge =
							put_slot(c, ft + i * iw, gva);
						if (ge != PE_LOAD_OK)
							return ge;
						c->out->thunks++;
						c->out->imports++;
						continue;
					}
				}
				/* a program's own stub for this import: the code bytes go in the thunk
				 * page like any other thunk */
				if (pe_stub_hook) {
					uint8_t code[128];
					size_t n = pe_stub_hook(module, mod_len, fname, fname_len, code,
								sizeof(code));
					if (n) {
						if (c->thunk_used + n > (uint32_t)(c->thunk_end - c->thunk_va))
							return PE_LOAD_E_THUNKS;
						uint64_t thunk = c->thunk_va + c->thunk_used;
						if (!put_bytes(c->space, thunk, code, n))
							return PE_LOAD_E_MAP;
						c->thunk_used += (uint32_t)n;
						c->out->thunks++;
						enum pe_load_err se =
							put_slot(c, ft + i * iw, thunk);
						if (se != PE_LOAD_OK)
							return se;
						c->out->imports++;
						continue;
					}
				}
				struct dll_module *m = NULL;
				st = dll_resolve(c->reg, module, mod_len, fname, fname_len, &r, &m);
			}
			if (st != DLL_OK) {
				/* name the import in the report, then fail like Windows fails */
				size_t k = 0;
				for (; k + 1 < sizeof(c->out->failed) && k < mod_len; k++)
					c->out->failed[k] = module[k];
				if (k + 2 < sizeof(c->out->failed)) {
					c->out->failed[k++] = '!';
					for (size_t j = 0; k + 1 < sizeof(c->out->failed) &&
							   j < fname_len; j++, k++)
						c->out->failed[k] = fname[j];
				}
				c->out->failed[k] = '\0';
				return st == DLL_E_PROC_NOT_FOUND ? PE_LOAD_E_PROC : PE_LOAD_E_IMPORT;
			}
			uint64_t thunk = 0;
			enum pe_load_err e = add_thunk(c, &r, module, fname, fname_len, &thunk);
			if (e != PE_LOAD_OK)
				return e;
			enum pe_load_err we = put_slot(c, ft + i * iw, thunk);
			if (we != PE_LOAD_OK)
				return we;
			c->out->imports++;
		}
	}
	return PE_LOAD_OK;
}

/* ---------- the load itself ---------- */
void pe_unload(struct vmm_space *space, const struct pe_loaded *l)
{
	if (!space || !l || l->pages == 0)
		return;
	for (uint32_t r = 0; r < l->runs && r < PE_LOAD_MAX_RUNS; r++)
		for (uint32_t i = 0; i < l->run_len[r]; i++) {
			uint64_t va = l->base + ((uint64_t)l->run_first[r] + i) * PAGE_SIZE;
			uint64_t pa = 0, fl = 0;
			if (!vmm_translate(space, va, &pa, &fl))
				continue;
			if (vmm_unmap(space, va))
				pmm_free(pa & ~(PAGE_SIZE - 1), 0);
		}
}

enum pe_load_err pe_load(struct vmm_space *space, const struct pe_image *img, uint64_t base,
                         struct dll_registry *reg, bool user, struct pe_loaded *out)
{
	if (!out)
		return PE_LOAD_E_IMAGE;
	memset(out, 0, sizeof(*out));
	if (!space || !img || !img->data || img->image_size == 0)
		return PE_LOAD_E_IMAGE;
	if (base == 0)
		base = img->image_base;
	/*
	 * An image with no base relocation directory cannot be moved: its absolute addresses are the
	 * ones it was linked with. Loading it anywhere else is refused rather than quietly moved to
	 * the base it was built for, because a caller that asked for one address and got another has
	 * been told nothing, and the failure that follows lands in the program rather than the loader.
	 * Asking for the image's own base is the load that works, and the caller can see that.
	 */
	{
		uint32_t rsz = 0;
		if (base != img->image_base && pe_dir_off(img, PE_DIR_BASERELOC, &rsz) == PE_OFF_NONE) {
			last_reloc_type = 0;
			return PE_LOAD_E_RELOC;
		}
	}
	/* Windows allocates at 64 KiB granularity; an unaligned base is a caller bug */
	if ((base & 0xFFFF) != 0)
		return PE_LOAD_E_BASE;
	uint64_t thunk_rva = align_up(img->image_size, PAGE_SIZE);
	uint64_t total = thunk_rva + PAGE_SIZE;
	if (!span_ok(base, total) || base < PAGE_SIZE)
		return PE_LOAD_E_OVERFLOW;

	out->base = base;
	out->image_size = img->image_size;
	out->thunk_va = base + thunk_rva;

	/* 1. map every page a section or the headers cover, with its final access */
	uint32_t mapped = 0;
	for (uint64_t rva = 0; rva < total; rva += PAGE_SIZE) {
		struct page_perm p = page_perm(img, (uint32_t)rva, (uint32_t)thunk_rva);
		if (!p.covered)
			continue;
		if (p.writable && p.executable) {
			out->pages = mapped;
			pe_unload(space, out);
			return PE_LOAD_E_WX;
		}
		uint64_t flags = VM_P | (user ? VM_U : 0) | (p.writable ? VM_W : 0) |
				 (p.executable ? 0 : VM_NX);
		uint64_t frame = pmm_alloc_zero(0);
		if (!frame) {
			out->pages = mapped;
			pe_unload(space, out);
			return PE_LOAD_E_MEMORY;
		}
		/* Below 4 GiB the kernel's own identity map is in the way, so a page goes in as a
		 * private mapping; above it the space's own tables take it. A 32-bit image lives
		 * below 4 GiB by definition, which is why this is not a detail of one path. */
		bool mapok = (base + rva) < 0x100000000ULL
				     ? vmm_map_private(space, base + rva, frame, flags)
				     : vmm_map(space, base + rva, frame, flags);
		if (!mapok) {
			pmm_free(frame, 0);
			out->pages = mapped;
			pe_unload(space, out);
			return PE_LOAD_E_MAP;
		}
		/* record the page in the run list, extending the last run when it is adjacent */
		uint32_t pg = (uint32_t)(rva / PAGE_SIZE);
		if (out->runs && out->run_first[out->runs - 1] + out->run_len[out->runs - 1] == pg) {
			out->run_len[out->runs - 1]++;
		} else if (out->runs < PE_LOAD_MAX_RUNS) {
			out->run_first[out->runs] = pg;
			out->run_len[out->runs] = 1;
			out->runs++;
		} else {
			/* more runs than a 32-section image can have: refuse, never leak a page */
			(void)vmm_unmap(space, base + rva);
			pmm_free(frame, 0);
			out->pages = mapped;
			pe_unload(space, out);
			return PE_LOAD_E_IMAGE;
		}
		mapped++;
		out->pages = mapped;
	}
	out->pages = mapped;

	enum pe_load_err e = PE_LOAD_OK;

	/* 2. the headers, then each section's file bytes, at their RVAs */
	uint32_t hdr = img->headers_size < img->size ? img->headers_size : (uint32_t)img->size;
	if (hdr && !put_bytes(space, base, img->data, hdr)) {
		e = PE_LOAD_E_MAP;
		goto fail;
	}
	for (uint32_t i = 0; i < img->section_count; i++) {
		const struct pe_section *s = &img->sec[i];
		if (s->raw_size == 0)
			continue;
		if (s->raw_off + s->raw_size > img->size) {
			e = PE_LOAD_E_IMAGE;
			goto fail;
		}
		if (!put_bytes(space, base + s->rva, img->data + s->raw_off, s->raw_size)) {
			e = PE_LOAD_E_MAP;
			goto fail;
		}
	}

	/* 3. relocations, before anything can execute the code */
	e = apply_relocs(space, img, base, &out->relocations);
	if (e != PE_LOAD_OK)
		goto fail;

	/* 4. imports: one thunk per imported function, its address into the import table */
	struct import_ctx c = {
		.space = space, .reg = reg, .img = img, .out = out,
		.thunk_va = out->thunk_va, .thunk_used = 0, .thunk_end = out->thunk_va + PAGE_SIZE,
	};
	e = do_imports(&c);
	if (e != PE_LOAD_OK)
		goto fail;
	return PE_LOAD_OK;

fail:
	pe_unload(space, out);
	return e;
}

uint64_t pe_loaded_export(const struct pe_loaded *l, const struct pe_image *img, const char *name,
                          size_t len)
{
	uint32_t rva = 0, fwd = 0, fwd_len = 0;
	if (!l || !img || !name)
		return 0;
	if (pe_export_find(img, name, len, &rva, &fwd, &fwd_len) != PE_OK)
		return 0;
	return l->base + rva;
}
