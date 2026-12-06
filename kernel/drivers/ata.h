/* SPDX-License-Identifier: Apache-2.0 */
/*
 * ATA PIO: the smallest thing that reads a real disk.
 *
 * Programmed I/O, no interrupts, no DMA, no bus mastering: select a drive, put an LBA in three
 * registers, ask for sectors, and poll the status port until the data is there. It is slow and
 * it is what every PC since 1984 has understood.
 *
 * The port layer is a table of function pointers so the controller logic can be tested against
 * a model of a drive on a machine with no hardware to put it on. On metal it is the real
 * inb/outb.
 *
 * Nothing here may hang the machine: every wait has a budget, the bus is reset before probing,
 * and a bus or drive that does not answer is a line on the console, not a spin.
 */
#ifndef DRIVERS_ATA_H
#define DRIVERS_ATA_H

#include <emberix/types.h>

#define ATA_MAX_DISKS 4

struct ata_ports {
	uint8_t (*inb)(uint16_t port);
	uint16_t (*inw)(uint16_t port);
	void (*outb)(uint16_t port, uint8_t v);
	void (*outw)(uint16_t port, uint16_t v);
};

/* What the probe found, for the shell's `disk` command. */
struct ata_disk {
	bool present;
	bool slave;
	uint16_t io;                /* the command block base */
	uint64_t sectors;
	char model[41];
};

/* Probes both buses, primary and secondary, master and slave. Registers one block device per
 * disk found and returns how many. With log, each finding is one line on the console. */
unsigned ata_probe(const struct ata_ports *ports, bool log);

/* The real port I/O, or NULL in a host build where there are no ports. */
const struct ata_ports *ata_hw_ports(void);

const struct ata_disk *ata_disk(unsigned i);
unsigned ata_found(void);
void ata_reset_state(void);

#endif
