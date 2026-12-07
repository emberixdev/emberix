/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The driver manager end to end on the host: a fake bus, fake cards, real INF files in a real
 * (in-memory) /System/Drivers, and the bind records that come out. This is the test that says
 * the chain works - bus -> INF file -> module -> card -> state the shell prints - rather than
 * that each piece compiles.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/drivers/drvmgr.h"
#include "../kernel/fs/vfs.h"
#include "harness.h"

/* ---- fake Bochs VBE card ---- */
static uint16_t card_reg[16];
static uint16_t card_index;

static uint16_t card_in16(void *ctx, uint16_t port)
{
	(void)ctx;
	if (port != 0x1CFu)
		return 0xFFFFu;
	return card_reg[card_index & 0xFu];
}

static void card_out16(void *ctx, uint16_t port, uint16_t value)
{
	(void)ctx;
	if (port == 0x1CEu)
		card_index = value;
	else if (port == 0x1CFu)
		card_reg[card_index & 0xFu] = value;
}

static const struct dispi_io dispi = { card_in16, card_out16, NULL };

/* ---- fake e1000 register block ---- */
#define E1000_REGS 0x5600
static uint32_t regs[E1000_REGS / 4];

/* ---- fake ports for the audio card ---- */
static uint16_t ports[256];

static uint16_t port_in16(void *ctx, uint16_t port)
{
	(void)ctx;
	return ports[port & 0xFFu];
}

static void port_out16(void *ctx, uint16_t port, uint16_t value)
{
	(void)ctx;
	ports[port & 0xFFu] = value;
}

static uint32_t port_in32(void *ctx, uint16_t port)
{
	(void)ctx;
	return ports[port & 0xFFu];
}

static void port_out32(void *ctx, uint16_t port, uint32_t value)
{
	(void)ctx;
	ports[port & 0xFFu] = (uint16_t)value;
}

static uint8_t byte_in8(void *ctx, uint16_t port)
{
	(void)ctx;
	return (uint8_t)ports[port & 0xFFu];
}

static void byte_out8(void *ctx, uint16_t port, uint8_t value)
{
	(void)ctx;
	ports[port & 0xFFu] = value;
}

static const struct audio_io audioio = { port_in16, port_out16, port_in32, port_out32, NULL,
					 byte_in8, byte_out8 };
#define FAKE_BAR 0xFD100000u

static uint32_t mmio_in32(void *ctx, uint32_t addr)
{
	(void)ctx;
	uint32_t off = addr - FAKE_BAR;
	if (off >= E1000_REGS)
		return 0xFFFFFFFFu;
	return regs[off / 4];
}

static void mmio_out32(void *ctx, uint32_t addr, uint32_t value)
{
	(void)ctx;
	uint32_t off = addr - FAKE_BAR;
	if (off >= E1000_REGS)
		return;
	if (off == 0x0000u && (value & (1u << 26)))
		value &= ~(1u << 26);          /* the card clears its own reset bit */
	regs[off / 4] = value;
}

static const struct net_io netio = { byte_in8, byte_out8, mmio_in32, mmio_out32, NULL };

static void put(const char *name, const char *text)
{
	int dir = vfs_ensure_dir("/System/Drivers");
	int f = vfs_child(dir, name);
	if (f < 0)
		f = vfs_create(dir, name);
	CHECK(f >= 0);
	CHECK(vfs_set_contents(f, text, strlen(text)));
}

int main(void)
{
	CHECK(vfs_init(NULL, 0));
	CHECK(vfs_ensure_dir("/System/Drivers") >= 0);

	/* the driver files the system ships, trimmed to three */
	put("display-bochs.inf",
	    "[driver]\nname=display-bochs\nmodule=display_bochs\nvendor=0x1234\ndevice=0x1111\n"
	    "order=10\n");
	put("net-e1000.inf",
	    "[driver]\nname=net-e1000\nmodule=net_e1000\nvendor=0x8086\ndevice=0x100e\n"
	    "order=10\n");
	put("audio-ac97.inf",
	    "[driver]\nname=audio-ac97\nmodule=audio_ac97\nvendor=0x8086\ndevice=0x2415\n"
	    "order=10\n");
	/* a file that names a module this kernel does not have: it parses, and binding refuses it */
	put("net-madeup.inf",
	    "[driver]\nname=net-madeup\nmodule=net_from_mars\nvendor=0x14e4\ndevice=0x1677\n");

	/* the fake machine */
	memset(card_reg, 0, sizeof(card_reg));
	card_reg[0] = 0xB0C5;
	memset(regs, 0, sizeof(regs));
	regs[0x0008 / 4] = 0x2;                         /* link up */
	regs[0x5400 / 4] = 0x33221100u;
	regs[0x5404 / 4] = 0x00005544u;
	memset(ports, 0xFF, sizeof(ports));   /* nothing answers on the audio ports */

	struct pci_bus bus;
	memset(&bus, 0, sizeof(bus));
	bus.present = true;
	struct pci_device *dev;
	dev = &bus.dev[bus.count++];
	memset(dev, 0, sizeof(*dev));
	dev->vendor = 0x8086;
	dev->device = 0x1237;
	dev->class_code = 0x06;
	dev = &bus.dev[bus.count++];
	memset(dev, 0, sizeof(*dev));
	dev->slot = 2;
	dev->vendor = 0x1234;
	dev->device = 0x1111;
	dev->class_code = 0x03;
	dev->bar[0] = 0xFD000000u;
	dev = &bus.dev[bus.count++];
	memset(dev, 0, sizeof(*dev));
	dev->slot = 3;
	dev->vendor = 0x8086;
	dev->device = 0x100E;
	dev->class_code = 0x02;
	dev->bar[0] = FAKE_BAR;
	dev = &bus.dev[bus.count++];
	memset(dev, 0, sizeof(*dev));
	dev->slot = 4;
	dev->vendor = 0x8086;
	dev->device = 0x2415;
	dev->class_code = 0x04;
	dev->bar[0] = 0xC000u | 1u;
	dev->bar[1] = 0xC100u | 1u;
	dev = &bus.dev[bus.count++];
	memset(dev, 0, sizeof(*dev));
	dev->slot = 5;
	dev->vendor = 0x14E4;
	dev->device = 0x1677;
	dev->class_code = 0x02;                          /* no INF claims this one */

	struct display_mode fw;
	memset(&fw, 0, sizeof(fw));
	fw.width = 800;
	fw.height = 600;
	fw.bpp = 32;
	fw.base = 0xFD000000u;
	fw.pitch = 800 * 4;

	drvmgr_use_io(&dispi, &netio, &audioio);
	CHECK(drvmgr_reload_bus(&bus, &fw));
	const struct drvmgr *m = drvmgr_state();
	CHECK(m->started);
	CHECK(m->files == 4);
	CHECK(m->infs.count == 4);
	CHECK(m->binds == 4);                            /* the bridge has no file */

	/* the display: the bochs INF claims it and the extensions answer */
	CHECK(m->disp.kind == DISPLAY_BOCHS);
	CHECK(m->disp.can_set_mode);
	CHECK(m->bind[0].ok);
	CHECK(strcmp(m->bind[0].driver, "display-bochs") == 0);

	/* the network card: reset, MAC read */
	CHECK(m->net.kind == NET_E1000);
	CHECK(m->net.mac_valid && m->net.mac[0] == 0x00 && m->net.mac[5] == 0x55);

	/* the audio card: the driver ran, and the codec did not answer */
	CHECK(m->audio.kind == AUDIO_AC97);
	CHECK(!m->bind[2].ok);
	CHECK(strstr(m->bind[2].note, "no codec") != NULL);

	/* the file naming a module the kernel does not have: refused by name */
	bool refused = false;
	for (unsigned i = 0; i < m->binds; i++)
		if (strcmp(m->bind[i].driver, "net-madeup") == 0) {
			refused = true;
			CHECK(!m->bind[i].ok);
			CHECK(strstr(m->bind[i].note, "no such module") != NULL);
		}
	CHECK(refused);

	/* every device of a class we drive was claimed by a file, even the one whose module
	 * does not exist: the refusal is per device, not a silent skip */
	CHECK(m->unbound == 0);

	/* ---- a mode line in the display driver's file, the whole way ---- */
	const char *why = "";
	CHECK(!drvmgr_apply_mode(NULL, &why));            /* no mode= line yet */
	CHECK(strcmp(why, "no mode= in the display driver's INF") == 0);
	/* the line comes from the image: the driver's file is written with one, and a bind reads
	 * it. There is no shell command behind this, because the tree is in RAM and a mode written
	 * at run time would be gone before the next boot could apply it. */
	int dir = vfs_find("/System/Drivers");
	int f = vfs_child(dir, "display-bochs.inf");
	char text[512];
	size_t got = vfs_read(f, 0, text, vfs_size(f));
	CHECK(got == vfs_size(f));
	text[got] = '\0';
	char with_mode[600];
	int n = snprintf(with_mode, sizeof(with_mode), "%smode=1024x768\n", text);
	CHECK(n > 0 && (size_t)n < sizeof(with_mode));
	CHECK(drvmgr_install("display-bochs.inf", with_mode, (size_t)n, &why));
	got = vfs_read(f, 0, text, vfs_size(f));
	CHECK(got == vfs_size(f));
	text[got] = '\0';
	CHECK(strstr(text, "mode=1024x768") != NULL);
	struct display_mode now;
	CHECK(drvmgr_apply_mode(&now, &why));
	CHECK(now.width == 1024 && now.height == 768);
	CHECK(strcmp(why, "mode set") == 0);
	/* asking again is a no-op that says so */
	CHECK(!drvmgr_apply_mode(&now, &why));
	CHECK(strcmp(why, "already in that mode") == 0);
	/* a mode line that is not a mode is refused, and the desktop keeps the mode it has */
	static const char bad_inf[] = "[driver]\nname=display-bochs\nmodule=display_bochs\n"
				      "vendor=0x1234\ndevice=0x1111\norder=10\nmode=9999x9999\n";
	CHECK(drvmgr_install("display-bochs.inf", bad_inf, sizeof(bad_inf) - 1, &why));
	CHECK(!drvmgr_apply_mode(&now, &why));
	CHECK(strstr(why, "does not parse") != NULL);
	/* and the good file goes back, so the rest of this test starts where it expects to */
	CHECK(drvmgr_install("display-bochs.inf", with_mode, (size_t)n, &why));

	/* ---- install and remove ---- */
	CHECK(!drvmgr_install("bad.inf", "[driver]\nname=bad\n", 19, &why));
	CHECK(why[0] != '\0');
	CHECK(!drvmgr_install("mars.inf", "[driver]\nname=mars\nmodule=net_from_mars\n", 40, &why));
	CHECK(strcmp(why, "module not in this kernel") == 0);
	const char *newdrv =
		"[driver]\nname=net-e1000-extra\nmodule=net_e1000\nvendor=0x8086\ndevice=0x100e\n"
		"order=5\n";
	CHECK(drvmgr_install("net-extra.inf", newdrv, strlen(newdrv), &why));
	CHECK(strcmp(why, "installed") == 0);
	CHECK(drvmgr_state()->infs.count == 5);
	/* the lower order now wins the e1000 */
	CHECK(strcmp(drvmgr_state()->bind[1].driver, "net-e1000-extra") == 0);
	CHECK(drvmgr_remove("net-e1000-extra", &why));
	CHECK(strcmp(why, "removed") == 0);
	CHECK(drvmgr_state()->infs.count == 4);
	CHECK(!drvmgr_remove("net-e1000-extra", &why));
	CHECK(strcmp(why, "no such driver") == 0);

	/* a machine with no bus binds nothing and still reports a display driver */
	CHECK(!drvmgr_reload_bus(NULL, &fw));
	CHECK(drvmgr_state()->binds == 0);
	CHECK(drvmgr_state()->disp.kind == DISPLAY_GENERIC);
	TEST_DONE();
}
