/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The system timer: the local APIC timer, with the 8254 PIT as the fallback.
 *
 * The manifesto wants a fast, quiet machine, so the tick is the only periodic interrupt and
 * everything else is masked. The LAPIC timer's frequency is not architectural, so it is
 * calibrated here against the TSC (which was already calibrated against the PIT at boot):
 * run the timer free for a few milliseconds, compare the counts it burned with the cycles
 * the TSC burned, and derive counts per second. If there is no usable local APIC, the PIT
 * drives IRQ0 instead and the log says which one is in use.
 */
#ifndef ARCH_APIC_H
#define ARCH_APIC_H
#include <emberix/types.h>

#define APIC_TIMER_VECTOR    0x40
#define APIC_SPURIOUS_VECTOR 0xFF
#define TIMER_HZ             100          /* 10 ms: enough for an interactive bias, cheap */

/* Returns true if the local APIC is usable and enabled. */
bool apic_init(uint64_t lapic_base);
bool apic_ready(void);
/* Set LINT0 to ExtINT delivery so the 8259's lines reach the processor. False when there is no
 * usable local APIC, in which case the 8259 talks to the processor directly and nothing is
 * needed here anyway. */
bool apic_extint_enable(void);
void apic_eoi(void);
uint32_t apic_id(void);

/* Starts the tick: LAPIC timer if possible, otherwise the PIT. Returns the source name. */
const char *timer_start(uint32_t hz, uint64_t tsc_khz);
/* Acknowledges a timer interrupt and accounts it. Called from the interrupt dispatcher. */
void timer_irq(uint8_t vector);
uint64_t timer_ticks(void);
const char *timer_source(void);

#endif
