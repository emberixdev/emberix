/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "../arch/x86_64/apic.h"
#include "i8042.h"

struct ring {
	uint8_t *buf;
	unsigned cap;
	unsigned head;
	unsigned tail;
	unsigned count;
	unsigned dropped;
	unsigned high;      /* the most bytes it ever held: a ring that only grows is a leak */
};

static uint8_t kbuf[I8042_KEY_RING];
static uint8_t mbuf[I8042_MOUSE_RING];
static struct ring kring = { kbuf, I8042_KEY_RING, 0, 0, 0, 0, 0 };
static struct ring mring = { mbuf, I8042_MOUSE_RING, 0, 0, 0, 0, 0 };

static bool ready;
static unsigned k_irqs, m_irqs;
static unsigned port_bytes;   /* every byte taken from 0x60 by any path: what the device delivered */

static bool ring_push(struct ring *r, uint8_t b)
{
	if (r->count == r->cap) {
		r->dropped++;
		return false;
	}
	r->buf[r->tail] = b;
	r->tail = (r->tail + 1) % r->cap;
	r->count++;
	if (r->count > r->high)
		r->high = r->count;
	return true;
}

static uint8_t ring_pop(struct ring *r)
{
	if (!r->count)
		return 0;
	uint8_t b = r->buf[r->head];
	r->head = (r->head + 1) % r->cap;
	r->count--;
	return b;
}

unsigned i8042_key_pending(void) { return kring.count; }
unsigned i8042_mouse_pending(void) { return mring.count; }
uint8_t i8042_key_pop(void) { return ring_pop(&kring); }
uint8_t i8042_mouse_pop(void) { return ring_pop(&mring); }
unsigned i8042_key_irqs(void) { return k_irqs; }
unsigned i8042_mouse_irqs(void) { return m_irqs; }
unsigned i8042_key_dropped(void) { return kring.dropped; }
unsigned i8042_mouse_dropped(void) { return mring.dropped; }

void i8042_probe(unsigned seconds)
{
	unsigned aux = 0, kbd = 0;
	unsigned irq0 = m_irqs, port0 = i8042_port_bytes();
	uint64_t end = timer_ticks() + (uint64_t)seconds * TIMER_HZ;
	while (timer_ticks() < end) {
		uint8_t st = inb(0x64);
		if (!(st & 0x01))
			continue;
		if (st & 0x20)
			aux++;
		else
			kbd++;
		(void)inb(0x60);          /* take the byte, so the next one can set OBF again */
	}
	kprintf("ps2probe: %u s, aux bytes %u, keyboard bytes %u, mouse IRQs %u -> %u, port bytes %u -> %u\n",
		seconds, aux, kbd, irq0, m_irqs, port0, i8042_port_bytes());
}
bool i8042_irq_ready(void) { return ready; }
unsigned i8042_port_bytes(void) { return port_bytes; }

unsigned i8042_mouse_drain(unsigned budget)
{
	unsigned n = 0;
	while (n < budget && mring.count) {
		(void)ring_pop(&mring);
		n++;
	}
	return n;
}

/* A bounded wait for the controller's input buffer to empty, because a controller that never
 * answers must not hold up the boot. */
static void ctl_wait(void)
{
	for (unsigned i = 0; i < 100000; i++) {
		if (!(inb(0x64) & 0x02))
			return;
	}
}

/* One byte from the aux port, waiting for it: the mouse answers every command with an ACK, and a
 * device that has not been configured does something reasonable-looking and wrong. */
static bool aux_read(uint8_t *out, unsigned spins_max)
{
	for (unsigned i = 0; i < spins_max; i++) {
		uint8_t st = inb(0x64);
		if (st & 0x01) {
			uint8_t b = inb(0x60);
			port_bytes++;
			if (st & 0x20) {
				*out = b;
				return true;
			}
		}
	}
	return false;
}

/* A command to the mouse: 0xD4 says the next byte is the aux port's, then the ACK comes back. */
static bool aux_cmd(uint8_t cmd)
{
	ctl_wait();
	outb(0x64, 0xD4);
	ctl_wait();
	outb(0x60, cmd);
	uint8_t ack = 0;
	return aux_read(&ack, 200000) && ack == 0xFA;
}

static void drain_controller(void)
{
	for (unsigned i = 0; i < 64; i++) {
		if (!(inb(0x64) & 0x01))
			return;
		(void)inb(0x60);
		port_bytes++;
	}
}

/* The rings themselves, at their limits and one past: what the boot line reports. Run before the
 * lines are opened, so it cannot disturb a real keypress, and it restores the counters it uses. */
static void ring_selftest(unsigned *checks, unsigned *failed)
{
	unsigned c = 0, f = 0;
	unsigned saved_kdrop = kring.dropped, saved_mdrop = mring.dropped;

	/* Empty: a pop returns 0 and does not move the ring backwards. */
	c++; if (ring_pop(&kring) != 0 || kring.count != 0) { f++; }

	/* Exactly full, then one past: the last one is refused and counted, and nothing already
	 * in the ring is overwritten. */
	for (unsigned i = 0; i < I8042_KEY_RING; i++) {
		c++; if (!ring_push(&kring, (uint8_t)(i + 1))) { f++; }
	}
	c++; if (kring.count != I8042_KEY_RING) { f++; }
	c++; if (ring_push(&kring, 0xAA)) { f++; }
	c++; if (kring.dropped != saved_kdrop + 1) { f++; }
	c++; if (kring.count != I8042_KEY_RING) { f++; }

	/* Drain in order: the refused byte never entered, and the first byte out is the first in. */
	for (unsigned i = 0; i < I8042_KEY_RING; i++) {
		c++; if (ring_pop(&kring) != (uint8_t)(i + 1)) { f++; }
	}
	c++; if (kring.count != 0) { f++; }

	/* The same at the mouse's larger ring, filled and emptied twice, to catch a wrap that
	 * only goes wrong once. */
	for (unsigned round = 0; round < 2; round++) {
		for (unsigned i = 0; i < I8042_MOUSE_RING; i++) {
			c++; if (!ring_push(&mring, (uint8_t)(i * 7 + round))) { f++; }
		}
		c++; if (mring.count != I8042_MOUSE_RING) { f++; }
		c++; if (ring_push(&mring, 0x55)) { f++; }
		for (unsigned i = 0; i < I8042_MOUSE_RING; i++) {
			c++; if (ring_pop(&mring) != (uint8_t)(i * 7 + round)) { f++; }
		}
		c++; if (mring.count != 0) { f++; }
	}

	/* The ring never grew past its capacity, and the counters are back where they were. */
	c++; if (kring.high > I8042_KEY_RING || mring.high > I8042_MOUSE_RING) { f++; }
	kring.dropped = saved_kdrop;
	mring.dropped = saved_mdrop;

	*checks = c;
	*failed = f;
}

bool i8042_irq_init(void)
{
	if (ready)
		return true;

	unsigned checks = 0, failed = 0;
	ring_selftest(&checks, &failed);

	/* Whatever the controller already had waiting was queued before anyone was listening; it
	 * is not a keypress the user made against this screen. */
	drain_controller();

	/* The controller's own configuration byte: keyboard and mouse interrupts on, neither
	 * clock disabled. */
	ctl_wait();
	outb(0x64, 0x20);
	unsigned spins = 0;
	while (!(inb(0x64) & 0x01) && spins++ < 100000)
		;
	uint8_t cfg = inb(0x60);
	cfg |= 0x03;                    /* IRQ1 and IRQ12 */
	cfg &= (uint8_t)~(0x10 | 0x20); /* both clocks enabled */
	ctl_wait();
	outb(0x64, 0x60);
	ctl_wait();
	outb(0x60, cfg);
	ctl_wait();

	/* The mouse's own configuration. Nothing here was ever sent before: the device was left at
	 * whatever the firmware had set, which is why injected moves arrived as a trickle. The
	 * sample rate is the guest's to choose (0xF3), and 200/s is the fastest the device takes;
	 * 8 counts/mm resolution, then data reporting on. */
	outb(0x64, 0xA8);                 /* the aux port itself */
	ctl_wait();
	bool rate_ok = aux_cmd(0xF3) && aux_cmd(0xC8);
	bool res_ok = aux_cmd(0xE8) && aux_cmd(0x03);
	bool on_ok = aux_cmd(0xF4);
	uint8_t id = 0;
	bool id_ok = aux_cmd(0xF2) && aux_read(&id, 200000);
	kprintf("Input: mouse 200 samples/s %s, 8 counts/mm %s, reporting %s, device id %s %u\n",
		rate_ok ? "set" : "REFUSED", res_ok ? "set" : "REFUSED", on_ok ? "on" : "REFUSED",
		id_ok ? "ok" : "no answer", (unsigned)id);

	/* The 8259's INTR line has to reach the processor, and with the local APIC in charge that
	 * only happens when LINT0 is set to ExtINT delivery. */
	if (!apic_extint_enable()) {
		kprintf("Input: the local APIC will not take the 8259's line, so input stays polled "
			"(rings %u/%u, %u checks, %u failed)\n",
			(unsigned)I8042_KEY_RING, (unsigned)I8042_MOUSE_RING, checks, failed);
		return false;
	}
	/* IRQ1 is the keyboard; IRQ2 is the cascade, and with it masked nothing on the slave -
	 * the mouse on IRQ12 - reaches the processor at all. */
	outb(0x21, (uint8_t)(inb(0x21) & ~0x06u));
	outb(0xA1, (uint8_t)(inb(0xA1) & ~0x10u));   /* IRQ12: the mouse */
	ready = true;
	kprintf("Input: keyboard on IRQ1, mouse on IRQ12 through the 8259's line (LINT0 ExtINT); "
		"rings %u/%u, order kept, one past the end refused (%u checks, %u failed)\n",
		(unsigned)I8042_KEY_RING, (unsigned)I8042_MOUSE_RING, checks, failed);
	return true;
}

void i8042_irq_keyboard(void)
{
	/* Drain the controller, do not take one byte and leave: the output buffer holds a single
	 * byte and the controller stalls until it is read, so a handler entered late - which an
	 * emulator makes normal - loses everything queued behind the first byte. */
	for (unsigned i = 0; i < 32; i++) {
		uint8_t st = inb(0x64);
		if (!(st & 0x01))
			break;
		uint8_t b = inb(0x60);
		port_bytes++;
		if (st & 0x20)
			(void)ring_push(&mring, b);   /* the mouse's byte, delivered on the keyboard's line */
		else
			(void)ring_push(&kring, b);
	}
	k_irqs++;
	outb(0x20, 0x20);                             /* the 8259, not the local APIC: ExtINT */
}

void i8042_irq_mouse(void)
{
	/* Same drain: everything waiting on this line is the mouse's. */
	for (unsigned i = 0; i < 32; i++) {
		if (!(inb(0x64) & 0x01))
			break;
		(void)ring_push(&mring, inb(0x60));
		port_bytes++;
	}
	m_irqs++;
	outb(0xA0, 0x20);                             /* the slave, then the master */
	outb(0x20, 0x20);
}
