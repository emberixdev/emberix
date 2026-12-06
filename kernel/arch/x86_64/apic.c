/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "cpu.h"
#include "apic.h"
#include "../core/sched.h"

#define LAPIC_ID        0x020
#define LAPIC_EOI       0x0B0
#define LAPIC_SVR       0x0F0
#define LAPIC_LVT_TIMER 0x320
#define LAPIC_LVT_LINT0 0x350
#define LAPIC_LVT_LINT1 0x360
#define LAPIC_TMR_INIT  0x380
#define LAPIC_TMR_CUR   0x390
#define LAPIC_TMR_DIV   0x3E0
#define IA32_APIC_BASE  0x1B
#define APIC_BASE_DEFAULT 0xFEE00000ULL
#define LVT_MASKED      0x00010000u
#define LVT_PERIODIC    0x00020000u
#define PIC_IRQ0_VECTOR 0x20

static volatile uint32_t *lapic;
static bool ready;
static uint64_t ticks;
static const char *source = "none";

static inline uint32_t lread(uint32_t off) { return lapic[off / 4]; }
static inline void lwrite(uint32_t off, uint32_t v) { lapic[off / 4] = v; }

bool apic_ready(void) { return ready; }
uint32_t apic_id(void) { return ready ? (lread(LAPIC_ID) >> 24) & 0xFF : 0; }
void apic_eoi(void) { if (ready) lwrite(LAPIC_EOI, 0); }

/* Probes: the in-service bit for a vector (LAPIC_ISR, 0x100..0x170) and the timer's live
 * count. A vector left in service blocks its own priority and lower, and no other code can
 * send that EOI afterwards, so this is the first thing to read when one interrupt stops and
 * a higher-priority one still arrives. */
bool apic_in_service(uint8_t vec)
{
	if (!ready)
		return false;
	uint32_t word = lread(0x100 + (uint32_t)(vec / 32) * 0x10);
	return (word >> (vec % 32)) & 1u;
}

uint32_t apic_timer_count(void) { return ready ? lread(0x390) : 0; }
uint32_t apic_timer_lvt(void) { return ready ? lread(LAPIC_LVT_TIMER) : 0; }
uint64_t timer_ticks(void) { return ticks; }

bool apic_init(uint64_t lapic_base)
{
	uint64_t base = lapic_base ? lapic_base : APIC_BASE_DEFAULT;
	wrmsr(IA32_APIC_BASE, rdmsr(IA32_APIC_BASE) | (1ULL << 11));   /* global enable */
	lapic = (volatile uint32_t *)(uintptr_t)base;

	lwrite(LAPIC_SVR, 0x100u | APIC_SPURIOUS_VECTOR);              /* software enable */
	lwrite(LAPIC_LVT_TIMER, LVT_MASKED);
	lwrite(LAPIC_LVT_LINT0, LVT_MASKED);
	lwrite(LAPIC_LVT_LINT1, LVT_MASKED);
	(void)lread(LAPIC_ID);                                          /* a read proves the page answers */
	ready = lread(LAPIC_SVR) == (0x100u | APIC_SPURIOUS_VECTOR);
	return ready;
}

/* Let the 8259's INTR line through. Delivery mode 7 is ExtINT: the local APIC hands the
 * interrupt to the processor as if it came from outside, with the vector the 8259 supplied.
 * Without this the PIC's lines are invisible once the local APIC is enabled, which is why
 * everything but the timer was polled. */
bool apic_extint_enable(void)
{
	if (!ready)
		return false;
	lwrite(LAPIC_LVT_LINT0, 0x700u);           /* ExtINT, unmasked */
	lwrite(LAPIC_LVT_LINT1, LVT_MASKED);
	return (lread(LAPIC_LVT_LINT0) & 0x700u) == 0x700u;
}

/* Burn the timer for about 10 ms and see how many counts that costs, using the TSC as the
 * yardstick (tsc_khz was calibrated against the PIT at boot). */
static uint64_t calibrate_counts_per_sec(uint64_t tsc_khz)
{
	lwrite(LAPIC_TMR_DIV, 0x3);                                     /* divide by 16 */
	lwrite(LAPIC_LVT_TIMER, APIC_TIMER_VECTOR);                     /* one-shot, unmasked */
	lwrite(LAPIC_TMR_INIT, 0xFFFFFFFFu);
	uint64_t t0 = rdtsc();
	uint64_t window = tsc_khz * 10;                                 /* ~10 ms of cycles */
	while (rdtsc() - t0 < window)
		cpu_relax();
	uint64_t t1 = rdtsc();
	uint32_t left = lread(LAPIC_TMR_CUR);
	lwrite(LAPIC_LVT_TIMER, LVT_MASKED);
	uint64_t used = 0xFFFFFFFFu - left;
	uint64_t elapsed = t1 - t0;
	if (elapsed == 0 || used < 100)
		return 0;
	return used * (tsc_khz * 1000ULL) / elapsed;
}

static void pit_start(uint32_t hz)
{
	uint32_t divisor = 1193182u / hz;
	if (divisor == 0 || divisor > 0xFFFF)
		divisor = 11932;
	outb(0x43, 0x36);                                               /* channel 0, lo/hi, mode 3 */
	outb(0x40, divisor & 0xFF);
	outb(0x40, divisor >> 8);
	outb(0x21, inb(0x21) & ~1u);                                    /* unmask IRQ0 */
	source = "8254 PIT, IRQ0";
}

const char *timer_start(uint32_t hz, uint64_t tsc_khz)
{
	ticks = 0;
	if (ready && tsc_khz) {
		uint64_t cps = calibrate_counts_per_sec(tsc_khz);
		uint64_t per_tick = cps / hz;
		if (per_tick >= 16 && per_tick <= 0xFFFFFFFFULL) {
			lwrite(LAPIC_TMR_DIV, 0x3);
			lwrite(LAPIC_TMR_INIT, (uint32_t)per_tick);
			lwrite(LAPIC_LVT_TIMER, LVT_PERIODIC | APIC_TIMER_VECTOR);
			source = "local APIC timer, periodic, calibrated against the TSC";
			return source;
		}
	}
	pit_start(hz);
	return source;
}

void timer_irq(uint8_t vector)
{
	if (vector == APIC_TIMER_VECTOR) {
		/* the EOI is sent by interrupt_dispatch, which every exit passes */
	} else if (vector == PIC_IRQ0_VECTOR) {
		outb(0x20, 0x20);                                       /* PIC end of interrupt */
	} else {
		return;
	}
	ticks++;
	sched_tick();
}

const char *timer_source(void) { return source; }
