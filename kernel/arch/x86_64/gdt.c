/* SPDX-License-Identifier: Apache-2.0 */
/* GDT + TSS. Layout is chosen so SYSCALL/SYSRET (Milestone 4) works unchanged. */
#include <kernel.h>
#include <emberix/layout.h>
#include "cpu.h"
#include "gdt_desc.h"

struct tss {
	uint32_t rsvd0;
	uint64_t rsp[3];
	uint64_t rsvd1;
	uint64_t ist[7];
	uint64_t rsvd2;
	uint16_t rsvd3;
	uint16_t iopb;
} __packed;

struct gdt_ptr {
	uint16_t limit;
	uint64_t base;
} __packed;

/* IST stacks: 1 = double fault, 2 = NMI, 3 = machine check. */
static uint8_t ist_stacks[3][IST_STACK_SIZE] __aligned(16);
static struct tss tss __aligned(16);
static uint64_t gdt[8] __aligned(16);

uint64_t gdt_ist_top(int n) { return (uint64_t)(uintptr_t)ist_stacks[n - 1] + IST_STACK_SIZE; }

/* TSS rsp0: the stack the CPU switches to on an interrupt from ring 3. The scheduler sets
 * it to the running thread's kernel stack on every switch, so a Cup never lands on another
 * thread's stack. */
void tss_set_rsp0(uint64_t rsp0) { tss.rsp[0] = rsp0; }
uint64_t tss_get_rsp0(void) { return tss.rsp[0]; }

void gdt_init(void)
{
	gdt[0] = 0;
	gdt[1] = GDT_DESC_FLAT(GDT_ACCESS_KCODE,   GDT_FLAGS_LONG);   /* 0x08 kernel code, 64-bit */
	gdt[2] = GDT_DESC_FLAT(GDT_ACCESS_KDATA,   GDT_FLAGS_PROT32); /* 0x10 kernel data */
	gdt[3] = GDT_DESC_FLAT(GDT_ACCESS_UCODE32, GDT_FLAGS_PROT32); /* 0x18 user code, 32-bit */
	gdt[4] = GDT_DESC_FLAT(GDT_ACCESS_UDATA,   GDT_FLAGS_PROT32); /* 0x20 user data */
	gdt[5] = GDT_DESC_FLAT(GDT_ACCESS_UCODE64, GDT_FLAGS_LONG);   /* 0x28 user code, 64-bit */

	memset(&tss, 0, sizeof(tss));
	tss.ist[0] = gdt_ist_top(1);
	tss.ist[1] = gdt_ist_top(2);
	tss.ist[2] = gdt_ist_top(3);
	tss.iopb = sizeof(tss);            /* no I/O permission bitmap */

	uint64_t base = (uint64_t)(uintptr_t)&tss;
	uint64_t limit = sizeof(tss) - 1;
	gdt[6] = (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) |
		 (((limit >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
	gdt[7] = base >> 32;

	struct gdt_ptr gp = { sizeof(gdt) - 1, (uint64_t)(uintptr_t)gdt };
	__asm__ volatile(
		"lgdt %0\n\t"
		"pushq %1\n\t"
		"leaq 1f(%%rip), %%rax\n\t"
		"pushq %%rax\n\t"
		"lretq\n"
		"1:\n\t"
		"movw %2, %%ax\n\t"
		"movw %%ax, %%ds\n\t"
		"movw %%ax, %%es\n\t"
		"movw %%ax, %%ss\n\t"
		"xorl %%eax, %%eax\n\t"
		"movw %%ax, %%fs\n\t"
		"movw %%ax, %%gs\n\t"
		"movw %3, %%ax\n\t"
		"ltr %%ax"
		: : "m"(gp), "i"(SEL_KERNEL_CS), "i"(SEL_KERNEL_DS), "i"(SEL_TSS)
		: "rax", "memory");
}
