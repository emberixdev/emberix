/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "../arch/x86_64/cpu.h"
#include "eclock.h"

static uint64_t base_tsc, mult;
static struct etime wall_base;
static bool wall_valid;

void eclock_init(uint64_t khz, const struct etime *wall)
{
	base_tsc = rdtsc();
	mult = eclock_mult_from_khz(khz);
	wall_valid = wall != NULL;
	if (wall)
		wall_base = *wall;
}

uint64_t eclock_monotonic_ns(void)
{
	return eclock_ticks_to_ns(rdtsc() - base_tsc, mult);
}

bool eclock_now(struct etime *out)
{
	if (!wall_valid || !mult)
		return false;
	*out = etime_add_nanos(wall_base, (int64_t)eclock_monotonic_ns());
	return true;
}
