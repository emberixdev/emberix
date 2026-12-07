/* SPDX-License-Identifier: Apache-2.0 */
/* IDT and exception entry. Interrupts stay masked in Milestone 1; faults panic. */
#include <kernel.h>
#include <emberix/layout.h>
#include "cpu.h"
#include "trap.h"
#include "apic.h"
#include "../core/cup.h"
#include "../drivers/net.h"
#include "../drivers/i8042.h"

struct idt_entry {
	uint16_t off_lo;
	uint16_t sel;
	uint8_t ist;
	uint8_t type_attr;
	uint16_t off_mid;
	uint32_t off_hi;
	uint32_t zero;
} __packed;

struct idt_ptr {
	uint16_t limit;
	uint64_t base;
} __packed;

extern char isr_stubs[], isr_stubs_end[];
static struct idt_entry idt[256] __aligned(16);

static void set_gate(int v, uint64_t handler, uint8_t ist)
{
	idt[v].off_lo = handler & 0xFFFF;
	idt[v].sel = SEL_KERNEL_CS;
	idt[v].ist = ist;
	idt[v].type_attr = 0x8E;           /* present, DPL0, 64-bit interrupt gate */
	idt[v].off_mid = (handler >> 16) & 0xFFFF;
	idt[v].off_hi = handler >> 32;
	idt[v].zero = 0;
}

/* A gate ring 3 may take: same IDT, DPL3, so `int 0x80` from a 32-bit program reaches it. It is
 * not 0x2E, which is where XP's own system call gate sits: a program that probes for XP must not
 * find our binding table there. */
extern void isr_compat80(void);

static void set_user_gate(int v, uint64_t handler)
{
	idt[v].off_lo = handler & 0xFFFF;
	idt[v].sel = SEL_KERNEL_CS;
	idt[v].ist = 0;
	idt[v].type_attr = 0xEE;           /* present, DPL3, 64-bit interrupt gate */
	idt[v].off_mid = (handler >> 16) & 0xFFFF;
	idt[v].off_hi = handler >> 32;
	idt[v].zero = 0;
}

void idt_init(void)
{
	/* Stubs are exactly 32 bytes each; verify the assembler agreed. */
	kassert((size_t)(isr_stubs_end - isr_stubs) == 256 * 32);

	for (int v = 0; v < 256; v++) {
		uint8_t ist = v == 8 ? 1 : v == 2 ? 2 : v == 18 ? 3 : 0;
		set_gate(v, (uint64_t)(uintptr_t)isr_stubs + (uint64_t)v * 32, ist);
	}
	set_user_gate(0x80, (uint64_t)(uintptr_t)isr_compat80);
	struct idt_ptr ip = { sizeof(idt) - 1, (uint64_t)(uintptr_t)idt };
	__asm__ volatile("lidt %0" : : "m"(ip));
}

static uint64_t unexpected_irqs;

uint64_t irq_unexpected_count(void) { return unexpected_irqs; }

void interrupt_dispatch(struct trapframe *tf)
{
	if (tf->vector < 32) {
		if (trap_classify(tf->cs) == TRAP_KILL_CUP) {
			uint64_t cr2 = 0;
			if (tf->vector == 14)
				__asm__ volatile("movq %%cr2, %0" : "=r"(cr2));
			cup_kill(tf->vector, tf->error, tf->rip, cr2, tf->rsp, tf->cs);   /* does not return */
		}
		exception_panic(tf);
	}
	/* Every exit from an interrupt passes this point - the normal return, and the two that
	 * never return (a Cup killed on the next interrupt, a ring 3 fault). The local APIC timer's
	 * end-of-interrupt is sent here, before any of them can leave, because a vector left in
	 * service blocks itself and every lower priority: the timer stops, the keyboard still
	 * arrives, and every thread created afterwards never gets a tick. That is exactly what the
	 * deliberate-kill path did - it ended the Cup's thread from inside the timer interrupt, so
	 * timer_irq never ran and no EOI was ever sent. The gates are interrupt gates, so IF is
	 * clear from entry to iretq and nothing can nest between this and the handler. */
	if (tf->vector == APIC_TIMER_VECTOR)
		apic_eoi();
	/* A Cup that has been asked to stop is ended here, on the next interrupt that finds it running
	 * in its own code - CPL 3, the same condition a fault uses. That condition matters: the
	 * teardown exits the current thread, so it is only correct when the interrupted thread is the
	 * Cup's. An interrupt taken in the kernel (the boot thread, the desktop loop) is not the
	 * place to end someone else's thread, and doing it there took the boot down. */
	if (cup_kill_pending() && (tf->cs & 3) == 3)
		cup_kill_deliberate();           /* does not return */

	if (tf->vector == APIC_SPURIOUS_VECTOR)
		return;                                  /* spurious: nothing to acknowledge */
	if (tf->vector == APIC_TIMER_VECTOR || tf->vector == 0x30) {
		timer_irq((uint8_t)tf->vector);
		return;
	}
	if (tf->vector == 0x31) {                        /* IRQ1: the keyboard */
		i8042_irq_keyboard();
		return;
	}
	if (tf->vector == 0x3C) {                        /* IRQ12: the mouse */
		i8042_irq_mouse();
		return;
	}
	if (tf->vector == NET_IRQ_VECTOR) {
		net_irq_handle();               /* off by default: the line is masked unless asked */
		return;
	}
	/* Everything else is masked. A stray interrupt is acknowledged and counted, never
	 * ignored silently: the boot log prints the number. */
	unexpected_irqs++;
	if (tf->vector >= 0x38 && tf->vector < 0x40)
		outb(0xA0, 0x20);
	if (tf->vector >= 0x30 && tf->vector < 0x38)
		outb(0x20, 0x20);
}

/* 8259 PICs: remap away from the exception vectors, then mask everything.
 * The APIC takes over in Milestone 3. */
void pic_disable(void)
{
	outb(0x20, 0x11); outb(0xA0, 0x11);
	outb(0x21, 0x30); outb(0xA1, 0x38);   /* master 0x30, slave 0x38: 0x2E stays free */
	outb(0x21, 0x04); outb(0xA1, 0x02);
	outb(0x21, 0x01); outb(0xA1, 0x01);
	outb(0x21, 0xFF); outb(0xA1, 0xFF);
}
