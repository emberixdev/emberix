/* SPDX-License-Identifier: Apache-2.0 */
/* Boot-time bring-up of the Milestone 2 memory system, Ember Time, the route engine,
 * the Spark table and the API maps. */
#ifndef CORE_BRINGUP_H
#define CORE_BRINGUP_H
#include <emberix/types.h>
#include "memmap.h"

/* Before boot_build_memmap: keep the allocator away from page tables that are live right now. */
void bringup_reserve_live_tables(void);
/* PMM, paging (W^X identity map), heap. Panics with a clear reason if a self-check fails. */
void bringup_memory(const struct memmap *mm);
void bringup_time(uint64_t tsc_khz);
void bringup_route(void);
void bringup_api(void);
void bringup_timer(uint64_t tsc_khz, uint64_t lapic_base);
void bringup_sched(uint64_t tsc_khz);
void bringup_cup(void);
void bringup_gate_probe(void);
/* The DLL registry, resolution and a real PE image mapped and run. False = layer skipped. */
bool bringup_dll(void);
void bringup_bench(uint64_t tsc_khz);
/* The system tree in memory, built from what the image carries. False = layer skipped. */
bool bringup_fs(void);
/* The PCI bus, the driver files in /System/Drivers, the drivers that bound, and the display
 * mode the display driver asks for. False = nothing bound (no PCI, or no driver files). */
bool bringup_drivers(void);
/* The desktop: the image library, the apps and the shell on the real screen. Runs until the
 * user leaves with F10. False = skipped (no framebuffer). */
bool bringup_desktop(void);

#endif
