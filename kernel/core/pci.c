/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "pci.h"

#define PCI_CONFIG_ADDR 0xCF8u
#define PCI_CONFIG_DATA 0xCFCu

static uint32_t hw_in32(void *ctx, uint16_t port)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	return 0xFFFFFFFFu;
#else
	return inl(port);
#endif
}

static void hw_out32(void *ctx, uint16_t port, uint32_t value)
{
	(void)ctx;
#ifdef HOST_TEST
	(void)port;
	(void)value;
#else
	outl(port, value);
#endif
}

static const struct pci_io hardware = { hw_in32, hw_out32, NULL };

const struct pci_io *pci_hardware_io(void)
{
	return &hardware;
}

static uint32_t cfg_read(const struct pci_io *io, uint8_t bus, uint8_t slot, uint8_t func,
			 uint8_t reg)
{
	uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
			((uint32_t)func << 8) | (uint32_t)(reg & 0xFCu);
	io->out32(io->ctx, PCI_CONFIG_ADDR, addr);
	return io->in32(io->ctx, PCI_CONFIG_DATA);
}

static void cfg_write(const struct pci_io *io, uint8_t bus, uint8_t slot, uint8_t func,
		      uint8_t reg, uint32_t value)
{
	uint32_t addr = 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
			((uint32_t)func << 8) | (uint32_t)(reg & 0xFCu);
	io->out32(io->ctx, PCI_CONFIG_ADDR, addr);
	io->out32(io->ctx, PCI_CONFIG_DATA, value);
}

bool pci_enable_bus_master(const struct pci_io *io, const struct pci_device *d)
{
	if (!io || !io->in32 || !io->out32 || !d)
		return false;
	uint32_t cmd = cfg_read(io, d->bus, d->slot, d->func, 0x04);
	/* Memory space (bit 1) and bus master (bit 2). Without bus master the card's DMA reads and
	 * writes do not happen at all: it consumes a descriptor, finds nothing where the descriptor
	 * was supposed to be, and completes without sending, which looks exactly like a broken
	 * transmit path. */
	cfg_write(io, d->bus, d->slot, d->func, 0x04, cmd | 0x6u);
	return (cfg_read(io, d->bus, d->slot, d->func, 0x04) & 0x6u) == 0x6u;
}

static void read_device(struct pci_device *d, const struct pci_io *io, uint8_t bus, uint8_t slot,
			uint8_t func)
{
	memset(d, 0, sizeof(*d));
	d->bus = bus;
	d->slot = slot;
	d->func = func;
	uint32_t id = cfg_read(io, bus, slot, func, 0x00);
	d->vendor = (uint16_t)(id & 0xFFFFu);
	d->device = (uint16_t)(id >> 16);
	uint32_t cls = cfg_read(io, bus, slot, func, 0x08);
	d->revision = (uint8_t)(cls & 0xFFu);
	d->prog_if = (uint8_t)((cls >> 8) & 0xFFu);
	d->subclass = (uint8_t)((cls >> 16) & 0xFFu);
	d->class_code = (uint8_t)((cls >> 24) & 0xFFu);
	uint32_t sub = cfg_read(io, bus, slot, func, 0x2C);
	d->subsys_vendor = (uint16_t)(sub & 0xFFFFu);
	d->subsys_device = (uint16_t)(sub >> 16);
	d->irq = (uint8_t)(cfg_read(io, bus, slot, func, 0x3C) & 0xFFu);
	for (unsigned i = 0; i < PCI_MAX_BARS; i++)
		d->bar[i] = cfg_read(io, bus, slot, func, (uint8_t)(0x10 + i * 4));
}

bool pci_enumerate(struct pci_bus *b, const struct pci_io *io)
{
	if (!b)
		return false;
	memset(b, 0, sizeof(*b));
	if (!io || !io->in32 || !io->out32)
		return false;
	/* Is there a host bridge at all? A machine without PCI answers all ones on the port. */
	uint32_t first = cfg_read(io, 0, 0, 0, 0x00);
	if (first == 0xFFFFFFFFu || first == 0 || (first & 0xFFFFu) == 0xFFFFu)
		return false;
	b->present = true;
	for (uint8_t bus = 0; bus < PCI_MAX_BUSES; bus++)
		for (uint8_t slot = 0; slot < 32; slot++) {
			/* function 0 first: the header type says whether the rest exist */
			uint32_t id = cfg_read(io, bus, slot, 0, 0x00);
			if (id == 0xFFFFFFFFu || (id & 0xFFFFu) == 0xFFFFu)
				continue;
			unsigned funcs = 1;
			uint8_t htype = (uint8_t)((cfg_read(io, bus, slot, 0, 0x0C) >> 16) & 0xFFu);
			if (htype & 0x80u)
				funcs = 8;
			for (unsigned f = 0; f < funcs; f++) {
				if (f) {
					id = cfg_read(io, bus, slot, (uint8_t)f, 0x00);
					if ((id & 0xFFFFu) == 0xFFFFu)
						continue;
				}
				if (b->count >= PCI_MAX_DEVICES) {
					b->truncated = true;
					continue;
				}
				read_device(&b->dev[b->count++], io, bus, slot, (uint8_t)f);
			}
		}
	return true;
}

const struct pci_device *pci_find(const struct pci_bus *b, uint16_t vendor, uint16_t device)
{
	if (!b)
		return NULL;
	for (unsigned i = 0; i < b->count; i++)
		if (b->dev[i].vendor == vendor && b->dev[i].device == device)
			return &b->dev[i];
	return NULL;
}

const struct pci_device *pci_find_class(const struct pci_bus *b, uint8_t cls, uint8_t sub)
{
	if (!b)
		return NULL;
	for (unsigned i = 0; i < b->count; i++)
		if (b->dev[i].class_code == cls && b->dev[i].subclass == sub)
			return &b->dev[i];
	return NULL;
}

bool pci_bar_is_io(const struct pci_device *d, unsigned i)
{
	if (!d || i >= PCI_MAX_BARS)
		return false;
	return (d->bar[i] & 1u) != 0;
}

uint32_t pci_bar_mmio(const struct pci_device *d, unsigned i)
{
	if (!d || i >= PCI_MAX_BARS)
		return 0;
	uint32_t v = d->bar[i];
	if ((v & 1u) || v == 0)
		return 0;
	uint32_t type = (v >> 1) & 3u;
	if (type == 2u)                       /* 64-bit BAR: the base is this dword, low bits only */
		return v & ~0xFu;
	return v & ~0xFu;
}

const char *pci_class_name(uint8_t cls, uint8_t sub)
{
	switch (cls) {
	case 0x00: return "unclassified";
	case 0x01:
		switch (sub) {
		case 0x01: return "IDE controller";
		case 0x06: return "SATA controller";
		case 0x08: return "NVMe controller";
		default: return "storage controller";
		}
	case 0x02: return "network controller";
	case 0x03: return "display controller";
	case 0x04: return "multimedia device";
	case 0x05: return "memory controller";
	case 0x06: return "bridge";
	case 0x07: return "serial bus";
	case 0x08: return "system peripheral";
	case 0x0C: return "serial bus controller";
	default: return "device";
	}
}
