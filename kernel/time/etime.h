/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Ember Time. The user-facing clock has a separate field for every unit
 * (year, month, day, hour, minute, second, nanosecond), no packed Unix integer in sight.
 * Underneath sits ONE exact counter, because "what is 90 days from now" and "which event
 * came first" are just integer math on a counter and just wrong on a pile of fields.
 *
 *   struct ember_date  what people and apps read and write   (calendar fields)
 *   struct etime       what the kernel stores and compares   (seconds + nanoseconds)
 *
 * Epoch: 2000-01-01 00:00:00 UTC (a Saturday). `sec` is a signed 64-bit count, so the
 * range is effectively unlimited and dates before 2000 work. Years are signed 32-bit.
 * No leap seconds: every day has exactly 86400 seconds (second field is 0..59).
 */
#ifndef TIME_ETIME_H
#define TIME_ETIME_H
#include <emberix/types.h>

struct etime {
	int64_t sec;            /* seconds since 2000-01-01 00:00:00 UTC */
	uint32_t nsec;          /* 0 .. 999 999 999, always counts forward */
};

struct ember_date {
	int32_t year;           /* e.g. 2026 (proleptic Gregorian, may be <= 0) */
	uint8_t month;          /* 1..12 */
	uint8_t day;            /* 1..31 */
	uint8_t hour;           /* 0..23 */
	uint8_t minute;         /* 0..59 */
	uint8_t second;         /* 0..59 */
	uint8_t weekday;        /* 1 = Monday .. 7 = Sunday (output only) */
	int16_t utc_offset_min; /* minutes east of UTC the fields are expressed in */
	uint32_t nanosecond;
};

bool etime_is_leap_year(int32_t year);
uint8_t etime_days_in_month(int32_t year, uint8_t month);
bool ember_date_valid(const struct ember_date *d);

/* Fields -> counter. Returns false (honest error) for an impossible date. */
bool etime_from_date(const struct ember_date *d, struct etime *out);
/* Counter -> fields shown in the given zone offset. Fills weekday. */
void etime_to_date(struct etime t, int16_t utc_offset_min, struct ember_date *out);

struct etime etime_add_seconds(struct etime t, int64_t secs);
struct etime etime_add_nanos(struct etime t, int64_t nanos);
/* Calendar arithmetic in a zone: day clamps to the end of the month (Jan 31 + 1 month = Feb 28/29). */
bool etime_add_months(struct etime t, int16_t utc_offset_min, int32_t months, struct etime *out);
int etime_compare(struct etime a, struct etime b);
int64_t etime_diff_seconds(struct etime a, struct etime b);   /* a - b, truncated toward -inf */

/* Days since 2000-01-01 for a calendar date (and back). Exposed for tests. */
int64_t etime_days_from_civil(int32_t y, uint8_t m, uint8_t d);
void etime_civil_from_days(int64_t days, int32_t *y, uint8_t *m, uint8_t *d);

/* "2026-12-04 23:43:09" or with a zone suffix "+02:00"; returns characters written. */
int ember_date_format(const struct ember_date *d, char *buf, size_t size);

/* Raw CMOS RTC registers, as read from hardware. */
struct rtc_raw {
	uint8_t sec, min, hour, day, month, year, century, status_b;
};
bool etime_from_rtc(const struct rtc_raw *r, struct ember_date *out);   /* RTC runs in UTC */

/* Monotonic clock scaling: ns = (tsc_delta * mult) >> 40, no division on the hot path. */
uint64_t eclock_mult_from_khz(uint64_t tsc_khz);
static inline uint64_t eclock_ticks_to_ns(uint64_t ticks, uint64_t mult)
{
	return (uint64_t)(((unsigned __int128)ticks * mult) >> 40);
}

#endif
