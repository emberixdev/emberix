/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The bar's settings, read from the store and written back to it. Kept out of wm.c so the window
 * manager stays a window manager: it does not know what a registry is, it knows how to be docked,
 * how thick it is and whether it is locked, and this file is the one place that translates between
 * those and the keys.
 */
#include <kernel.h>
#include "wm.h"
#include "../core/reg.h"
#include "../fs/vfs.h"
#include "../block/block.h"

/*
 * Where the store lives. /System in the pool is rebuilt from the boot image on every start, so a
 * value written there is gone at the next power cycle - which is what was happening: the bar saved
 * its keys and the next boot had never heard of them. The store belongs on the machine's own
 * volume, and it is mounted here, before the desktop asks for its settings, because the settings
 * are read at startup and a mount that happens later is later than the boot that needed it.
 *
 * A machine with no second disk keeps the pool path: the desktop still comes up, its settings just
 * do not survive a boot, and the log says so rather than pretending.
 */
#define WM_REG_VOLUME "/Disk"
#define WM_REG_HIVE   "/Disk/registry.txt"

static const char *store_path(void)
{
	static const char *path;
	if (path)
		return path;
	if (vfs_find(WM_REG_VOLUME) < 0) {
		for (unsigned i = 0; i < blk_count(); i++) {
			struct block_dev *d = blk_at(i);
			if (!d || !strcmp(d->name, "hd0"))
				continue;      /* hd0 is the boot image itself */
			if (vfs_mount(d, WM_REG_VOLUME) >= 0)
				break;
		}
	}
	if (vfs_find(WM_REG_VOLUME) >= 0) {
		path = WM_REG_HIVE;
	} else {
		path = WM_REG_STORE;
		kprintf("[info] Registry: no data volume, so %s is not carried across a boot\n", path);
	}
	return path;
}

void wm_apply_registry(void)
{
	unsigned v;
	if (reg_get_dword(WM_REG_TASKBAR, "Dock", &v) && v <= WM_TASKBAR_RIGHT)
		wm_taskbar_set_dock((int)v);
	if (reg_get_dword(WM_REG_TASKBAR, "Thickness", &v) && v > 0)
		wm_taskbar_set_thickness((int)v);
	if (reg_get_dword(WM_REG_TASKBAR, "Locked", &v))
		wm_taskbar_set_locked(v != 0);
}

void wm_save_registry(void)
{
	reg_set_dword(WM_REG_TASKBAR, "Dock", (unsigned)wm_taskbar_dock());
	reg_set_dword(WM_REG_TASKBAR, "Thickness", (unsigned)wm_taskbar_thickness());
	reg_set_dword(WM_REG_TASKBAR, "Locked", wm_taskbar_locked() ? 1u : 0u);
	/* The file is the whole point of a store: a value that is not written is a value the next
	 * boot has never heard of. A write that fails says so - a setting that silently did not
	 * persist is worse than one that refused. */
	if (!reg_save(store_path()))
		kprintf("[warn] Registry: %s; the settings are in memory only\n", reg_error());
}

void wm_registry_boot(void)
{
	const char *store = store_path();
	reg_reset();
	if (reg_load(store))
		kprintf("[ ok ] Registry: %u values from %s\n", reg_count(), store);
	else
		kprintf("[info] Registry: %s; the defaults stand\n", reg_error());
	wm_apply_registry();
	/* the bar's state is a setting like any other, so the store carries it from the first boot
	 * rather than only after someone changes it */
	wm_save_registry();
}
