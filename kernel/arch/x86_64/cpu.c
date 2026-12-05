/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "cpu.h"

struct cpu_info g_cpu;

static void regs_to_str(char *out, uint32_t a, uint32_t b, uint32_t c)
{
	memcpy(out, &a, 4);
	memcpy(out + 4, &b, 4);
	memcpy(out + 8, &c, 4);
	out[12] = 0;
}

void cpu_detect(void)
{
	uint32_t a, b, c, d;
	struct cpu_info *ci = &g_cpu;

	cpuid(0, 0, &a, &b, &c, &d);
	ci->max_leaf = a;
	regs_to_str(ci->vendor, b, d, c);

	cpuid(0x80000000, 0, &a, &b, &c, &d);
	ci->max_ext_leaf = a;

	uint32_t l1_ecx = 0, l1_edx = 0;
	if (ci->max_leaf >= 1) {
		cpuid(1, 0, &a, &b, &c, &d);
		uint32_t base_family = (a >> 8) & 0xF, base_model = (a >> 4) & 0xF;
		ci->stepping = a & 0xF;
		ci->family = base_family == 0xF ? base_family + ((a >> 20) & 0xFF) : base_family;
		ci->model = (base_family == 0x6 || base_family == 0xF)
			? base_model | (((a >> 16) & 0xF) << 4) : base_model;
		l1_ecx = c;
		l1_edx = d;
	}
	ci->pae = l1_edx & (1u << 6);
	ci->apic = l1_edx & (1u << 9);
	ci->pat = l1_edx & (1u << 16);
	ci->sse2 = l1_edx & (1u << 26);
	ci->sse42 = l1_ecx & (1u << 20);
	ci->x2apic = l1_ecx & (1u << 21);
	ci->pcid = l1_ecx & (1u << 17);
	ci->xsave = l1_ecx & (1u << 26);
	ci->avx = l1_ecx & (1u << 28);
	ci->rdrand = l1_ecx & (1u << 30);
	ci->hypervisor_present = l1_ecx & (1u << 31);

	if (ci->max_leaf >= 7) {
		cpuid(7, 0, &a, &b, &c, &d);
		ci->fsgsbase = b & (1u << 0);
		ci->avx2 = b & (1u << 5);
		ci->smep = b & (1u << 7);
		ci->erms = b & (1u << 9);
		ci->rdseed = b & (1u << 18);
		ci->smap = b & (1u << 20);
		ci->umip = c & (1u << 2);
	}

	ci->phys_bits = 36;
	ci->virt_bits = 48;
	if (ci->max_ext_leaf >= 0x80000001) {
		cpuid(0x80000001, 0, &a, &b, &c, &d);
		ci->nx = d & (1u << 20);
		ci->gb_pages = d & (1u << 26);
		ci->rdtscp = d & (1u << 27);
	}
	if (ci->max_ext_leaf >= 0x80000007) {
		cpuid(0x80000007, 0, &a, &b, &c, &d);
		ci->tsc_invariant = d & (1u << 8);
	}
	if (ci->max_ext_leaf >= 0x80000008) {
		cpuid(0x80000008, 0, &a, &b, &c, &d);
		ci->phys_bits = a & 0xFF;
		ci->virt_bits = (a >> 8) & 0xFF;
	}
	if (ci->max_ext_leaf >= 0x80000004) {
		for (uint32_t i = 0; i < 3; i++) {
			cpuid(0x80000002 + i, 0, &a, &b, &c, &d);
			memcpy(ci->brand + 16 * i, &a, 4);
			memcpy(ci->brand + 16 * i + 4, &b, 4);
			memcpy(ci->brand + 16 * i + 8, &c, 4);
			memcpy(ci->brand + 16 * i + 12, &d, 4);
		}
		ci->brand[48] = 0;
	} else {
		memcpy(ci->brand, "unknown x86-64 CPU", 19);
	}
	if (ci->hypervisor_present) {
		cpuid(0x40000000, 0, &a, &b, &c, &d);
		regs_to_str(ci->hypervisor, b, c, d);
	}
}

/* Turn on every hardware protection the CPU offers. */
void cpu_enable_protections(void)
{
	/* SSE has to work before a program can use the Windows calling convention: it passes every
	 * float argument in xmm0-xmm3, which is how opengl32.dll is called. Clearing CR0.EM and
	 * setting CR0.MP makes the xmm registers usable, and the two CR4 bits tell the CPU that the
	 * operating system saves and restores them. The kernel itself is compiled with
	 * -mgeneral-regs-only and never touches them. */
	write_cr0((read_cr0() & ~CR0_EM) | CR0_MP | CR0_WP);
	if (g_cpu.nx)
		wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_NXE);
	uint64_t cr4 = read_cr4();
	if (g_cpu.smep) cr4 |= CR4_SMEP;
	if (g_cpu.smap) cr4 |= CR4_SMAP;   /* user access will use stac/clac from Milestone 4 */
	if (g_cpu.umip) cr4 |= CR4_UMIP;
	cr4 |= CR4_OSFXSR | CR4_OSXMMEXCPT;
	write_cr4(cr4);
}

static const char *yn(bool v) { return v ? "yes" : "no"; }

void cpu_print(void)
{
	const struct cpu_info *c = &g_cpu;
	const char *brand = c->brand;
	while (*brand == ' ')
		brand++;
	kprintf("CPU: %s\n", brand);
	kprintf("     %s family %u model %u stepping %u, %u-bit phys / %u-bit virt\n",
		c->vendor, c->family, c->model, c->stepping, c->phys_bits, c->virt_bits);
	if (c->hypervisor_present)
		kprintf("     running under hypervisor: %s\n", c->hypervisor);
	kprintf("     NX:%s SMEP:%s SMAP:%s UMIP:%s PCID:%s 1GiB-pages:%s\n",
		yn(c->nx), yn(c->smep), yn(c->smap), yn(c->umip), yn(c->pcid), yn(c->gb_pages));
	kprintf("     APIC:%s x2APIC:%s PAT:%s RDRAND:%s RDSEED:%s ERMS:%s inv-TSC:%s\n",
		yn(c->apic), yn(c->x2apic), yn(c->pat), yn(c->rdrand), yn(c->rdseed),
		yn(c->erms), yn(c->tsc_invariant));
}
