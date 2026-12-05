/* SPDX-License-Identifier: Apache-2.0 */
#ifndef TIME_ECLOCK_H
#define TIME_ECLOCK_H
#include "etime.h"

/* Starts the clock: tsc_khz from calibration, wall = the time right now (UTC), or NULL if unknown. */
void eclock_init(uint64_t tsc_khz, const struct etime *wall);
uint64_t eclock_monotonic_ns(void);          /* since eclock_init, never goes backwards */
bool eclock_now(struct etime *out);          /* wall clock, false if the wall time was never set */
bool rtc_read(struct ember_date *out);       /* arch/x86_64/rtc.c */

#endif
