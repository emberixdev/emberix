/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI configuration space: finding the devices a machine has.
 *
 * Two ports, and one 32-bit address that says which function and which 16-byte register block
 * you want: 0xCF8 takes the address, 0xCFC gives the data. That is the whole of PCI 2.x
 * configuration access, and it is the only way to learn what hardware is on the bus, which is
 * what the driver manager needs before it can match an INF file to a device.
 *
 * Every read goes through `struct pci_io` so a host test can put a fake bus behind it. A machine
 * with no host bridge answers all ones, which is the case this code must survive: the desktop
 * has to come up on such a machine (or in a VM without PCI) with no driver bound and no fuss.
 */
#ifndef CORE_PCI_H
#define CORE_PCI_H

#include <emberix/types.h>

#define PCI_MAX_DEVICES 32
#define PCI_MAX_BARS    6
#define PCI_ANY         0xFFFFu

/* How many buses are scanned. Machines with more than this behind bridges exist; this one
 * scans the first few and says so, rather than guessing at a recursive walk it cannot test. */
#define PCI_MAX_BUSES   2

struct pci_io {
	uint32_t (*in32)(void *ctx, uint16_t port);
	void (*out32)(void *ctx, uint16_t port, uint32_t value);
	void *ctx;
};

struct pci_device {
	uint8_t bus, slot, func;
	uint16_t vendor, device;
	uint16_t subsys_vendor, subsys_device;
	uint8_t class_code, subclass, prog_if, revision;
	uint8_t irq;
	uint32_t bar[PCI_MAX_BARS];
};

struct pci_bus {
	struct pci_device dev[PCI_MAX_DEVICES];
	unsigned count;
	bool present;      /* a device answered at 0:0.0 */
	bool truncated;    /* the machine has more devices than the table holds */
};

/* Reads every function on every slot of the first PCI_MAX_BUSES buses. False when there is no
 * host bridge, and then the table is empty and nothing else changes. */
bool pci_enumerate(struct pci_bus *b, const struct pci_io *io);
const struct pci_device *pci_find(const struct pci_bus *b, uint16_t vendor, uint16_t device);
/* The first device of a class, for a display or a network controller whose id is not known. */
const struct pci_device *pci_find_class(const struct pci_bus *b, uint8_t cls, uint8_t sub);
/* A memory BAR's base address with its type bits removed; 0 for an empty or I/O BAR. */
uint32_t pci_bar_mmio(const struct pci_device *d, unsigned i);
bool pci_bar_is_io(const struct pci_device *d, unsigned i);
/* Sets memory space and bus master in the command register, and says whether both read back set.
 * A device whose bus master bit is clear cannot DMA, whatever its own registers say. */
bool pci_enable_bus_master(const struct pci_io *io, const struct pci_device *d);
const struct pci_io *pci_hardware_io(void);
const char *pci_class_name(uint8_t cls, uint8_t sub);
#endif
