/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The driver manager: what hardware is there, which driver claims it, and what happened.
 *
 * The shape is the one Windows and every other system with INF files settled on: the bus is
 * enumerated, each device is matched against the driver files, the best match is bound, and the
 * result is a list you can read. The driver files are real files in /System/Drivers, written at
 * boot by the system generator and editable afterwards: the shell can install one, remove one,
 * and list them, and the manager re-reads the directory and rebinds.
 *
 * The one thing the files cannot do is carry code. `module=` names a module the kernel was built
 * with; a file that names one it does not have is refused by name, in the log, rather than
 * silently ignored. Loading a third-party binary driver into the kernel is not implemented and
 * this file says so rather than implying otherwise.
 *
 * Nothing here is trusted to succeed: a machine with no PCI, a device with no driver, a card
 * that will not reset, and a driver file that does not parse are all states the manager records
 * and the boot survives.
 */
#ifndef DRIVERS_DRVMGR_H
#define DRIVERS_DRVMGR_H

#include "../core/pci.h"
#include "inf.h"
#include "display.h"
#include "net.h"
#include "audio.h"

#define DRVMGR_MAX_BIND 12
#define DRVMGR_DIR      "/System/Drivers"
#define DRVMGR_TEXT_MAX 1024

struct drv_bind {
	char device[44];                  /* "00:03.0 8086:100e network controller" */
	char driver[INF_NAME_MAX + 1];    /* the INF that claimed it, "" when none did */
	char module[INF_MODULE_MAX + 1];
	bool ok;
	char note[52];
};

struct drvmgr {
	bool started;
	struct pci_bus bus;
	struct inf_set infs;
	struct display_mode fw;           /* the firmware's mode, what the generic driver keeps */
	struct drv_bind bind[DRVMGR_MAX_BIND];
	unsigned binds;
	unsigned files;                   /* INF files read from the directory */
	unsigned unbound;                 /* devices of a class we drive, with no driver */
	struct display disp;
	struct net_device net;
	struct audio_device audio;
};

/* The testbed entry: puts fake ports behind the display, network and audio drivers, so the
 * whole path - bus, INF, module, card - can be traced on a host with no hardware. The kernel
 * never calls it, and every NULL means "the real ports". */
void drvmgr_use_io(const struct dispi_io *dispi, const struct net_io *net,
		   const struct audio_io *audio);
/* The testbed entry: binds a bus the caller supplies instead of the machine's, so the matching
 * and the bind records can be checked without hardware. */
bool drvmgr_reload_bus(const struct pci_bus *bus, const struct display_mode *firmware);
/* Enumerates the bus, reads /System/Drivers, and binds. Safe to call again after an install or
 * a removal: it rebuilds everything from the bus and the directory. */
bool drvmgr_reload(const struct display_mode *firmware);
const struct drvmgr *drvmgr_state(void);
/* Sets the mode the display driver's INF asks for, when it can. `why` says what happened either
 * way, and is never NULL after the call. */
bool drvmgr_apply_mode(struct display_mode *out, const char **why);
/* Writes an INF file into /System/Drivers and reloads. The text must parse and name a module the
 * kernel has. */
bool drvmgr_install(const char *file_name, const char *text, size_t len, const char **why);
bool drvmgr_remove(const char *driver_name, const char **why);
/* There is no drvmgr_set_display_mode(): the resolution is the image's. The display driver's
 * file carries the mode= line the boot reads, the tree it lives in is in RAM, and sysgen writes
 * the driver files again on every boot - so a mode written from the shell would be gone before
 * it could ever be applied. A command that reported success and changed nothing is exactly what
 * this system does not do. */
/* The modules the kernel carries, for the listing: "name" is the INF's module= value. */
unsigned drvmgr_module_count(void);
const char *drvmgr_module_name(unsigned i);
#endif
