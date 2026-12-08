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
/* The machine hive carries the name Windows gives the hive that holds the Software tree: no
 * extension, because a hive is not a text file with a format of its own on the outside. */
#define WM_REG_HIVE   "/Disk/SOFTWARE"
/* The name this store had before the rename. A disk that carries it keeps its settings: the old
 * file is read once and copied to the new name, and left where it is. */
#define WM_REG_HIVE_OLD "/Disk/registry.txt"
#define WM_REG_POOL   "/System/SOFTWARE"

static const char *store_path(void)
{
	static const char *path;
	if (path)
		return path;
	/* A volume is ours only when it says so: it already holds the hive, under the name it has now
	 * or the one it had before the rename. Mounting the first disk that happens to be attached and
	 * writing our file onto it is how a machine with a second disk loses someone else's data - and
	 * the hive's name is generic enough to collide with an unrelated file. A fresh volume is
	 * initialised as an explicit act, never as a side effect of booting with a disk attached. */
	bool ours = vfs_find(WM_REG_VOLUME) >= 0 &&
		    (vfs_find(WM_REG_HIVE) >= 0 || vfs_find(WM_REG_HIVE_OLD) >= 0);
	if (!ours) {
		for (unsigned i = 0; i < blk_count(); i++) {
			struct block_dev *d = blk_at(i);
			if (!d || !strcmp(d->name, "hd0"))
				continue;      /* hd0 is the boot image itself */
			if (vfs_mount(d, WM_REG_VOLUME) < 0)
				continue;
			if (vfs_find(WM_REG_HIVE) >= 0 || vfs_find(WM_REG_HIVE_OLD) >= 0) {
				ours = true;
				break;
			}
			/* not ours: it stays mounted, and nothing is written to it */
			kprintf("[info] Registry: %s is not a settings volume (no %s and no %s); "
				"it is left as it was\n", d->name, WM_REG_HIVE, WM_REG_HIVE_OLD);
		}
	}
	if (ours) {
		path = WM_REG_HIVE;
		if (vfs_find(WM_REG_HIVE) < 0 && vfs_find(WM_REG_HIVE_OLD) >= 0) {
			/* the disk predates the rename: read the old name once, write the new one, and
			 * keep the old file so a build from before the rename still finds it */
			if (reg_migrate_file(WM_REG_HIVE_OLD, WM_REG_HIVE)) {
				kprintf("[ ok ] Registry: %s was copied to %s; the old file is kept\n",
					WM_REG_HIVE_OLD, WM_REG_HIVE);
			} else {
				kprintf("[warn] Registry: %s could not be copied to %s (%s); the "
					"settings are read from the old name and it is the one that "
					"keeps them\n", WM_REG_HIVE_OLD, WM_REG_HIVE, reg_error());
				path = WM_REG_HIVE_OLD;
			}
		}
	} else {
		path = WM_REG_POOL;
		kprintf("[info] Registry: no data volume, so %s is not carried across a boot\n", path);
	}
	return path;
}

/*
 * An explicit act, never a side effect of a boot: put a hive on a data volume that has none yet.
 * store_path() refuses a volume with no hive, because writing our file onto the first disk that
 * happens to be attached is how someone else's data is lost. This is the other half of that rule -
 * the person asking for it, from the shell, with a volume attached on purpose.
 */
bool wm_registry_init_volume(char *out, size_t cap)
{
	if (!out || cap == 0)
		return false;
	out[0] = '\0';
	if (vfs_find(WM_REG_VOLUME) < 0) {
		for (unsigned i = 0; i < blk_count(); i++) {
			struct block_dev *d = blk_at(i);
			if (!d || !strcmp(d->name, "hd0"))
				continue;
			if (vfs_mount(d, WM_REG_VOLUME) >= 0)
				break;
		}
	}
	if (vfs_find(WM_REG_VOLUME) < 0) {
		ksnprintf(out, cap, "no data volume took a mount");
		return false;
	}
	if (vfs_find(WM_REG_HIVE) >= 0) {
		ksnprintf(out, cap, "%s already holds a hive", WM_REG_HIVE);
		return false;
	}
	if (vfs_find(WM_REG_HIVE_OLD) >= 0) {
		ksnprintf(out, cap, "%s holds the old name; a boot migrates it, this does not",
			  WM_REG_HIVE_OLD);
		return false;
	}
	if (!reg_save(WM_REG_HIVE)) {
		ksnprintf(out, cap, "%s", reg_error());
		return false;
	}
	ksnprintf(out, cap, "%s", WM_REG_HIVE);
	return true;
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
