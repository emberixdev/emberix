/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The i8042 controller as an interrupt source, not a polled port.
 *
 * Until now the desktop read port 0x60 once a frame and the machine was awake anyway. With the
 * idle fix the processor stops between frames, so input has to be able to wake it: the two lines
 * are unmasked, LINT0 of the local APIC is put into ExtINT delivery so the 8259's INTR reaches
 * the processor, and the byte is read inside the interrupt - once, here - and pushed into a small
 * ring the desktop drains. A scancode therefore cannot be lost between the interrupt and the
 * frame that would have polled for it, and cannot be read twice either.
 *
 * The rings drop when full and count what they dropped: a controller that keeps interrupting
 * must never overwrite a key the desktop has not read yet, and must never grow without bound.
 */
#ifndef DRIVERS_I8042_H
#define DRIVERS_I8042_H
#include <emberix/types.h>

#define I8042_KEY_RING   64
#define I8042_MOUSE_RING 256

/* Open the two lines. Reads and throws away whatever is already in the output buffer first, so a
 * byte the controller queued before the lines opened is not delivered as a phantom keypress.
 * Returns false when the local APIC cannot take the 8259's INTR line; the caller then keeps
 * polling, which still works, only without waking the processor. */
bool i8042_irq_init(void);
bool i8042_irq_ready(void);
unsigned i8042_port_bytes(void);

/* Called from the interrupt dispatcher for vector 0x31 (IRQ1) and 0x3C (IRQ12). Each reads the
 * data port when the controller says a byte is waiting and acknowledges the 8259. */
void i8042_irq_keyboard(void);
void i8042_irq_mouse(void);

/* What the desktop's pumps read: a status that says "a byte is waiting" and a read that pops one.
 * Popping an empty ring returns 0; the status is checked first, so that is a bug, not a case. */
unsigned i8042_key_pending(void);
unsigned i8042_mouse_pending(void);
uint8_t i8042_key_pop(void);
uint8_t i8042_mouse_pop(void);

/* Throw away at most `budget` mouse bytes. Used when the absolute pointer is driving the cursor
 * and the relative stream is not read: the controller keeps streaming, and an unread ring would
 * fill up and start counting drops that mean nothing. */
unsigned i8042_mouse_drain(unsigned budget);

/* A one-off instrument for the pointer investigation: watch the controller's status port for a
 * few seconds and report what arrived. A mouse byte waiting sets OBF with the aux bit; the
 * interrupt counter says whether it was ever announced. A harness move that leaves both at zero
 * never reached the controller at all. */
void i8042_probe(unsigned seconds);

/* Counters, for the idle watchdog line. */
unsigned i8042_key_irqs(void);
unsigned i8042_mouse_irqs(void);
unsigned i8042_key_dropped(void);
unsigned i8042_mouse_dropped(void);

#endif
