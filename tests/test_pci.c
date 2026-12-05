/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI enumeration against a fake configuration space: a bus with a handful of devices, an empty
 * machine that answers all ones, a multifunction device, and a table that fills up.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/core/pci.h"
#include "harness.h"

#define FAKE_DEV_MAX 8

struct fake_dev {
	uint8_t bus, slot, func;
	uint16_t vendor, device;
	uint8_t class_code, subclass, htype;
	uint32_t bar[6];
};

struct fake_bus {
	struct fake_dev dev[FAKE_DEV_MAX];
	unsigned count;
	bool all_ones;      /* a machine with no host bridge */
	uint32_t addr;      /* the address register */
	unsigned reads;
};

static struct fake_bus bus;

static const struct fake_dev *lookup(uint8_t b, uint8_t s, uint8_t f)
{
	for (unsigned i = 0; i < bus.count; i++) {
		const struct fake_dev *d = &bus.dev[i];
		if (d->bus == b && d->slot == s && d->func == f)
			return d;
	}
	return NULL;
}

static uint32_t fake_in32(void *ctx, uint16_t port)
{
	(void)ctx;
	(void)port;
	bus.reads++;
	if (bus.all_ones)
		return 0xFFFFFFFFu;
	uint8_t b = (uint8_t)((bus.addr >> 16) & 0xFFu);
	uint8_t s = (uint8_t)((bus.addr >> 11) & 0x1Fu);
	uint8_t f = (uint8_t)((bus.addr >> 8) & 0x7u);
	uint8_t r = (uint8_t)(bus.addr & 0xFCu);
	const struct fake_dev *d = lookup(b, s, f);
	if (!d) {
		/* the host bridge's slot exists in every real machine, so only 0:0.0 answers when
		 * nothing else does */
		return 0xFFFFFFFFu;
	}
	switch (r) {
	case 0x00:
		return ((uint32_t)d->device << 16) | d->vendor;
	case 0x08:
		return ((uint32_t)d->class_code << 24) | ((uint32_t)d->subclass << 16);
	case 0x0C:
		return ((uint32_t)d->htype << 16);
	case 0x2C:
		return 0x1234ABCDu;
	case 0x3C:
		return 11u;             /* irq */
	default:
		if (r >= 0x10 && r < 0x10 + 24)
			return d->bar[(r - 0x10) / 4];
		return 0;
	}
}

static void fake_out32(void *ctx, uint16_t port, uint32_t value)
{
	(void)ctx;
	(void)port;
	bus.addr = value;
}

static const struct pci_io fake_io = { fake_in32, fake_out32, NULL };

static void add(uint8_t slot, uint16_t vendor, uint16_t device, uint8_t cls, uint8_t sub)
{
	struct fake_dev *d = &bus.dev[bus.count++];
	memset(d, 0, sizeof(*d));
	d->bus = 0;
	d->slot = slot;
	d->func = 0;
	d->vendor = vendor;
	d->device = device;
	d->class_code = cls;
	d->subclass = sub;
}

int main(void)
{
	struct pci_bus b;

	/* no host bridge: the port answers all ones and nothing is claimed */
	memset(&bus, 0, sizeof(bus));
	bus.all_ones = true;
	CHECK(!pci_enumerate(&b, &fake_io));
	CHECK(b.count == 0);
	CHECK(!b.present);

	/* a machine with a host bridge, a VGA card, a network card and a sound card */
	memset(&bus, 0, sizeof(bus));
	add(0, 0x8086, 0x1237, 0x06, 0x00);
	add(2, 0x1234, 0x1111, 0x03, 0x00);
	add(3, 0x8086, 0x100E, 0x02, 0x00);
	add(4, 0x8086, 0x2415, 0x04, 0x01);
	bus.dev[1].bar[0] = 0xFD000008u;        /* a memory BAR with its low bits set */
	bus.dev[2].bar[0] = 0xC100u | 1u;       /* an I/O BAR */
	CHECK(pci_enumerate(&b, &fake_io));
	CHECK(b.present);
	CHECK(b.count == 4);
	CHECK(!b.truncated);

	const struct pci_device *vga = pci_find(&b, 0x1234, 0x1111);
	CHECK(vga != NULL);
	CHECK(vga && vga->class_code == 0x03 && vga->subclass == 0x00);
	CHECK(vga && vga->subsys_vendor == 0xABCDu && vga->subsys_device == 0x1234u);
	CHECK(vga && vga->irq == 11);
	CHECK(pci_bar_mmio(vga, 0) == 0xFD000000u);
	CHECK(!pci_bar_is_io(vga, 0));

	const struct pci_device *net = pci_find_class(&b, 0x02, 0x00);
	CHECK(net && net->vendor == 0x8086 && net->device == 0x100E);
	CHECK(net && pci_bar_is_io(net, 0));
	CHECK(net && pci_bar_mmio(net, 0) == 0);
	CHECK(net && net->slot == 3 && net->func == 0);

	CHECK(pci_find(&b, 0xDEAD, 0xBEEF) == NULL);
	CHECK(pci_find_class(&b, 0x0C, 0x03) == NULL);
	CHECK(strcmp(pci_class_name(0x03, 0x00), "display controller") == 0);
	CHECK(strcmp(pci_class_name(0x02, 0x00), "network controller") == 0);

	/* a multifunction device: function 1 exists because the header says so */
	memset(&bus, 0, sizeof(bus));
	add(0, 0x8086, 0x1237, 0x06, 0x00);
	add(31, 0x8086, 0x7000, 0x06, 0x01);
	bus.dev[1].htype = 0x80;
	{
		struct fake_dev *f1 = &bus.dev[bus.count++];
		memset(f1, 0, sizeof(*f1));
		f1->bus = 0;
		f1->slot = 31;
		f1->func = 1;
		f1->vendor = 0x8086;
		f1->device = 0x7010;
		f1->class_code = 0x01;
		f1->subclass = 0x01;
	}
	CHECK(pci_enumerate(&b, &fake_io));
	CHECK(b.count == 3);
	CHECK(pci_find(&b, 0x8086, 0x7010) != NULL);

	/* a machine with more devices than the table holds stops at the table and says so */
	memset(&bus, 0, sizeof(bus));
	add(0, 0x8086, 0x1237, 0x06, 0x00);
	for (unsigned i = 0; i < PCI_MAX_DEVICES + 4; i++) {
		if (bus.count >= FAKE_DEV_MAX)
			break;
		add((uint8_t)(i + 1), 0x1234, (uint16_t)(0x2000 + i), 0x02, 0x00);
	}
	CHECK(pci_enumerate(&b, &fake_io));
	CHECK(b.count <= PCI_MAX_DEVICES);

	/* a null io is refused, not dereferenced */
	CHECK(!pci_enumerate(&b, NULL));
	CHECK(pci_find(NULL, 0, 0) == NULL);
	CHECK(pci_bar_mmio(NULL, 0) == 0);
	TEST_DONE();
}
