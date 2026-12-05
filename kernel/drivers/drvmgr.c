/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "../fs/vfs.h"
#include "drvmgr.h"

/* The modules this kernel was built with. An INF names one of these; there is no other way in. */
enum drv_module_id {
	MOD_NONE = 0,
	MOD_DISPLAY_BOCHS,
	MOD_DISPLAY_GENERIC,
	MOD_NET_E1000,
	MOD_NET_RTL8139,
	MOD_AUDIO_AC97,
	MOD_AUDIO_HDA,
};

struct drv_module {
	const char *name;
	enum drv_module_id id;
};

static const struct drv_module modules[] = {
	{ "display_bochs", MOD_DISPLAY_BOCHS },
	{ "display_generic", MOD_DISPLAY_GENERIC },
	{ "net_e1000", MOD_NET_E1000 },
	{ "net_rtl8139", MOD_NET_RTL8139 },
	{ "audio_ac97", MOD_AUDIO_AC97 },
	{ "audio_hda", MOD_AUDIO_HDA },
};

#define MODULE_COUNT (sizeof(modules) / sizeof(modules[0]))

unsigned drvmgr_module_count(void)
{
	return (unsigned)MODULE_COUNT;
}

const char *drvmgr_module_name(unsigned i)
{
	return i < MODULE_COUNT ? modules[i].name : "";
}

static struct drvmgr mgr;
static char file_text[DRVMGR_TEXT_MAX];
/* The testbed's fake ports. NULL in the kernel, which means the real ones. */
static const struct dispi_io *io_dispi;
static const struct net_io *io_net;
static const struct audio_io *io_audio;

void drvmgr_use_io(const struct dispi_io *dispi, const struct net_io *net,
		   const struct audio_io *audio)
{
	io_dispi = dispi;
	io_net = net;
	io_audio = audio;
}

const struct drvmgr *drvmgr_state(void)
{
	return &mgr;
}

static enum drv_module_id module_id(const char *name)
{
	for (unsigned i = 0; i < MODULE_COUNT; i++)
		if (strcmp(modules[i].name, name) == 0)
			return modules[i].id;
	return MOD_NONE;
}

static bool ends_with_inf(const char *name)
{
	size_t n = strlen(name);
	if (n < 5)
		return false;
	const char *e = name + n - 4;
	return e[0] == '.' && (e[1] == 'i' || e[1] == 'I') && (e[2] == 'n' || e[2] == 'N') &&
	       (e[3] == 'f' || e[3] == 'F');
}

static unsigned load_dir(void)
{
	mgr.infs.count = 0;
	mgr.infs.errors = 0;
	int dir = vfs_find(DRVMGR_DIR);
	if (dir < 0)
		return 0;
	unsigned files = 0;
	for (int c = vfs_first_child(dir); c >= 0; c = vfs_next_sibling(c)) {
		if (!ends_with_inf(vfs_name(c)))
			continue;
		size_t size = vfs_size(c);
		if (size == 0 || size >= sizeof(file_text))
			continue;
		size_t got = vfs_read(c, 0, file_text, size);
		if (got != size)
			continue;
		inf_parse(&mgr.infs, file_text, got, vfs_name(c));
		files++;
	}
	return files;
}

/* Runs the module an INF named. Each one records its own state in the manager, so the shell can
 * show what the driver found. */
static bool run_module(enum drv_module_id id, const struct pci_device *dev, char *note,
		       size_t cap)
{
	switch (id) {
	case MOD_DISPLAY_BOCHS:
	case MOD_DISPLAY_GENERIC: {
		bool ok = display_probe(&mgr.disp, io_dispi ? io_dispi : dispi_hardware_io(),
					dev, &mgr.fw);
		ksnprintf(note, cap, "%s%s", mgr.disp.name, ok ? "" : " (no framebuffer)");
		return ok;
	}
	case MOD_NET_E1000:
	case MOD_NET_RTL8139: {
		bool ok = net_probe(&mgr.net, dev, io_net ? io_net : net_hardware_io());
		if (ok)
			(void)net_start(&mgr.net);   /* the packet path, when the card is one we drive */
		ksnprintf(note, cap, "%s", mgr.net.note);
		return ok;
	}
	case MOD_AUDIO_AC97:
	case MOD_AUDIO_HDA: {
		bool ok = audio_probe(&mgr.audio, dev, io_audio ? io_audio : audio_hardware_io());
		if (ok)
			(void)audio_start(&mgr.audio);   /* the stream path, when the codec answers */
		ksnprintf(note, cap, "%s", ok ? audio_note() : mgr.audio.note);
		return ok;
	}
	default:
		ksnprintf(note, cap, "module not in this kernel");
		return false;
	}
}

/* The classes worth a line when nothing claims them: a display, a network card, a sound card. */
static bool interesting_class(uint8_t cls)
{
	return cls == 0x03 || cls == 0x02 || cls == 0x04;
}

static void bind_devices(void)
{
	mgr.binds = 0;
	mgr.unbound = 0;
	memset(&mgr.disp, 0, sizeof(mgr.disp));
	memset(&mgr.net, 0, sizeof(mgr.net));
	memset(&mgr.audio, 0, sizeof(mgr.audio));
	mgr.disp.kind = DISPLAY_NONE;
	mgr.net.kind = NET_NONE;
	mgr.audio.kind = AUDIO_NONE;

	for (unsigned i = 0; i < mgr.bus.count; i++) {
		const struct pci_device *dev = &mgr.bus.dev[i];
		uint16_t class16 = (uint16_t)(((uint16_t)dev->class_code << 8) | dev->subclass);
		const struct inf_driver *inf = inf_match(&mgr.infs, dev->vendor, dev->device,
							 class16);
		if (!inf) {
			if (interesting_class(dev->class_code))
				mgr.unbound++;
			continue;
		}
		if (mgr.binds >= DRVMGR_MAX_BIND)
			continue;
		struct drv_bind *b = &mgr.bind[mgr.binds++];
		ksnprintf(b->device, sizeof(b->device), "%02x:%02x.%u %04x:%04x %s", dev->bus,
			  dev->slot, dev->func, dev->vendor, dev->device,
			  pci_class_name(dev->class_code, dev->subclass));
		ksnprintf(b->driver, sizeof(b->driver), "%s", inf->name);
		ksnprintf(b->module, sizeof(b->module), "%s", inf->module);
		enum drv_module_id id = module_id(inf->module);
		if (id == MOD_NONE) {
			b->ok = false;
			ksnprintf(b->note, sizeof(b->note), "no such module in the kernel");
			continue;
		}
		b->ok = run_module(id, dev, b->note, sizeof(b->note));
	}
}

/* Reads the directory again and binds what is there. The bus is whatever was enumerated last,
 * so installing a driver file does not need a second PCI scan - and a testbed bus survives. */
static void rebind(void)
{
	mgr.files = load_dir();
	bind_devices();
	/* No INF for the display, but the firmware left a framebuffer: the generic driver still
	 * owns the screen, because something has to. */
	if (mgr.disp.kind == DISPLAY_NONE && mgr.fw.width > 0) {
		const struct pci_device *vga = pci_find_class(&mgr.bus, 0x03, 0x00);
		display_probe(&mgr.disp, NULL, vga, &mgr.fw);
		if (mgr.disp.kind == DISPLAY_NONE) {
			mgr.disp.kind = DISPLAY_GENERIC;
			ksnprintf(mgr.disp.name, sizeof(mgr.disp.name), "generic-vga");
			mgr.disp.cur = mgr.fw;
		}
	}
}

bool drvmgr_reload_bus(const struct pci_bus *bus, const struct display_mode *firmware)
{
	memset(&mgr, 0, sizeof(mgr));
	if (firmware)
		mgr.fw = *firmware;
	if (bus) {
		mgr.bus = *bus;
		mgr.started = bus->present;
	}
	rebind();
	return mgr.started;
}

bool drvmgr_reload(const struct display_mode *firmware)
{
	memset(&mgr, 0, sizeof(mgr));
	if (firmware)
		mgr.fw = *firmware;
	mgr.started = pci_enumerate(&mgr.bus, pci_hardware_io());
	rebind();
	return mgr.started;
}

bool drvmgr_apply_mode(struct display_mode *out, const char **why)
{
	if (why)
		*why = "no display driver";
	if (mgr.disp.kind == DISPLAY_NONE)
		return false;
	if (mgr.disp.kind != DISPLAY_BOCHS) {
		if (why)
			*why = "the generic driver keeps the firmware's mode";
		return false;
	}
	/* which mode? the display driver's INF says, in its mode= line */
	const struct inf_driver *want = NULL;
	for (unsigned i = 0; i < mgr.infs.count; i++) {
		const struct inf_driver *d = &mgr.infs.drv[i];
		enum drv_module_id id = module_id(d->module);
		if ((id == MOD_DISPLAY_BOCHS || id == MOD_DISPLAY_GENERIC) && d->mode[0]) {
			want = d;
			break;
		}
	}
	if (!want) {
		if (why)
			*why = "no mode= in the display driver's INF";
		return false;
	}
	int w = 0, h = 0;
	if (!display_parse_mode(want->mode, &w, &h)) {
		if (why)
			*why = "the mode= line does not parse";
		return false;
	}
	if (w == mgr.disp.cur.width && h == mgr.disp.cur.height) {
		if (why)
			*why = "already in that mode";
		if (out)
			*out = mgr.disp.cur;
		return false;
	}
	if (!display_set_mode(&mgr.disp, w, h)) {
		if (why)
			*why = "the card refused the mode";
		return false;
	}
	if (out)
		*out = mgr.disp.cur;
	if (why)
		*why = "mode set";
	return true;
}

bool drvmgr_set_display_mode(const char *mode_text, const char **why)
{
	if (why)
		*why = "";
	int w = 0, h = 0;
	if (!display_parse_mode(mode_text, &w, &h)) {
		if (why)
			*why = "a mode looks like 1024x768, 320..1920 wide by 200..1200 high";
		return false;
	}
	const struct inf_driver *found = NULL;
	for (unsigned i = 0; i < mgr.infs.count; i++) {
		enum drv_module_id id = module_id(mgr.infs.drv[i].module);
		if (id == MOD_DISPLAY_BOCHS || id == MOD_DISPLAY_GENERIC) {
			found = &mgr.infs.drv[i];
			break;
		}
	}
	if (!found) {
		if (why)
			*why = "there is no display driver file to change";
		return false;
	}
	struct inf_driver copy = *found;
	ksnprintf(copy.mode, sizeof(copy.mode), "%dx%d", w, h);
	char text[DRVMGR_TEXT_MAX];
	size_t n = inf_format(&copy, text, sizeof(text));
	if (n == 0) {
		if (why)
			*why = "the driver file did not fit its buffer";
		return false;
	}
	int dir = vfs_find(DRVMGR_DIR);
	int f = dir >= 0 ? vfs_child(dir, copy.source) : -1;
	if (f < 0) {
		if (why)
			*why = "the driver's file is not in the tree";
		return false;
	}
	if (!vfs_set_contents(f, text, n)) {
		if (why)
			*why = "the file did not take the new contents";
		return false;
	}
	rebind();
	if (why)
		*why = "written; it takes effect at the next boot";
	return true;
}

bool drvmgr_install(const char *file_name, const char *text, size_t len, const char **why)
{
	if (why)
		*why = "";
	if (!file_name || !text || len == 0 || len >= DRVMGR_TEXT_MAX) {
		if (why)
			*why = "the file is empty or too large";
		return false;
	}
	/* parse it on its own first: a file that adds no driver is refused before it lands */
	struct inf_set check;
	memset(&check, 0, sizeof(check));
	unsigned added = inf_parse(&check, text, len, file_name);
	if (!added) {
		if (why)
			*why = "no [driver] section with a name and a module";
		return false;
	}
	for (unsigned i = 0; i < check.count; i++)
		if (module_id(check.drv[i].module) == MOD_NONE) {
			if (why)
				*why = "module not in this kernel";
			return false;
		}
	int dir = vfs_ensure_dir(DRVMGR_DIR);
	if (dir < 0) {
		if (why)
			*why = "the tree has no room for another file";
		return false;
	}
	int f = vfs_child(dir, file_name);
	if (f < 0)
		f = vfs_create(dir, file_name);
	if (f < 0) {
		if (why)
			*why = "could not create the file";
		return false;
	}
	if (!vfs_set_contents(f, text, len)) {
		if (why)
			*why = "the file did not fit";
		return false;
	}
	rebind();
	if (why)
		*why = "installed";
	return true;
}

bool drvmgr_remove(const char *driver_name, const char **why)
{
	if (why)
		*why = "";
	const struct inf_driver *d = inf_find(&mgr.infs, driver_name);
	if (!d) {
		if (why)
			*why = "no such driver";
		return false;
	}
	char path[VFS_NAME_MAX + 20];
	ksnprintf(path, sizeof(path), "%s/%s", DRVMGR_DIR, d->source);
	int node = vfs_find(path);
	if (node < 0) {
		if (why)
			*why = "the driver's file is not in the tree";
		return false;
	}
	if (!vfs_remove(node)) {
		if (why)
			*why = "the file could not be removed";
		return false;
	}
	rebind();
	if (why)
		*why = "removed";
	return true;
}
