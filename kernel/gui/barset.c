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
}

void wm_registry_boot(void)
{
	reg_reset();
	if (reg_load(WM_REG_STORE))
		kprintf("[ ok ] Registry: %u values from %s\n", reg_count(), WM_REG_STORE);
	else
		kprintf("[info] Registry: %s; the defaults stand\n", reg_error());
	wm_apply_registry();
	/* the bar's state is a setting like any other, so the store carries it from the first boot
	 * rather than only after someone changes it */
	wm_save_registry();
}
