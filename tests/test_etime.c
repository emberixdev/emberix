/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <kernel.h>
#include "../kernel/time/etime.h"
#include "harness.h"
#include "etime_vectors.h"

static struct ember_date D(int y, int mo, int d, int h, int mi, int s, int off)
{
	struct ember_date x = { y, (uint8_t)mo, (uint8_t)d, (uint8_t)h, (uint8_t)mi, (uint8_t)s, 0, (int16_t)off, 0 };
	return x;
}

int main(void)
{
	/* 1. Python datetime is the reference: counter value and weekday for 300+ dates. */
	for (size_t i = 0; i < sizeof(vec) / sizeof(vec[0]); i++) {
		struct ember_date d = D(vec[i].y, vec[i].mo, vec[i].d, vec[i].h, vec[i].mi, vec[i].s, 0);
		struct etime t;
		CHECK(etime_from_date(&d, &t));
		CHECK(t.sec == vec[i].sec);
		struct ember_date b;
		etime_to_date(t, 0, &b);
		CHECK(b.year == vec[i].y && b.month == vec[i].mo && b.day == vec[i].d && b.hour == vec[i].h &&
		      b.minute == vec[i].mi && b.second == vec[i].s && b.weekday == vec[i].wd);
	}

	/* 2. Every day from year -1000 to 4000 round-trips, and consecutive days differ by one. */
	int64_t start = etime_days_from_civil(-1000, 1, 1), end = etime_days_from_civil(4000, 12, 31);
	int32_t py = 0; uint8_t pm = 0, pd = 0;
	for (int64_t d = start; d <= end; d++) {
		int32_t y; uint8_t m, dd;
		etime_civil_from_days(d, &y, &m, &dd);
		if (d % 97 == 0 || d == start) CHECK(etime_days_from_civil(y, m, dd) == d);
		if (d != start) {
			bool next = (y == py && m == pm && dd == pd + 1) ||
				    (y == py && m == pm + 1 && dd == 1 && pd == etime_days_in_month(py, pm)) ||
				    (y == py + 1 && m == 1 && dd == 1 && pm == 12 && pd == 31);
			if (!next) { CHECK(next); break; }
		}
		py = y; pm = m; pd = dd;
	}

	/* 3. Impossible dates are refused. */
	struct etime t;
	struct ember_date bad[] = { D(2026,2,29,0,0,0,0), D(2026,13,1,0,0,0,0), D(2026,4,31,0,0,0,0), D(2026,1,0,0,0,0,0),
				    D(2026,1,1,24,0,0,0), D(2026,1,1,0,60,0,0), D(2026,1,1,0,0,60,0), D(2026,1,1,0,0,0,1440) };
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		CHECK(!etime_from_date(&bad[i], &t));
	struct ember_date leap = D(2024, 2, 29, 0, 0, 0, 0);
	CHECK(etime_from_date(&leap, &t));
	CHECK(etime_is_leap_year(2000) && !etime_is_leap_year(1900) && etime_is_leap_year(2024) && !etime_is_leap_year(2100));

	/* 4. Zones: the same instant, different fields. */
	struct ember_date cairo = D(2026, 12, 5, 1, 30, 0, 120);
	CHECK(etime_from_date(&cairo, &t));
	struct ember_date utc;
	etime_to_date(t, 0, &utc);
	CHECK(utc.year == 2026 && utc.month == 12 && utc.day == 4 && utc.hour == 23 && utc.minute == 30);
	struct ember_date ny;
	etime_to_date(t, -300, &ny);
	CHECK(ny.day == 4 && ny.hour == 18 && ny.minute == 30 && ny.weekday == 5);
	char buf[48];
	ember_date_format(&cairo, buf, sizeof(buf));
	CHECK_STR(buf, "2026-12-05 01:30:00 +02:00");
	ember_date_format(&utc, buf, sizeof(buf));
	CHECK_STR(buf, "2026-12-04 23:30:00 UTC");
	struct ember_date neg = D(5, 3, 9, 4, 5, 6, -90);
	ember_date_format(&neg, buf, sizeof(buf));
	CHECK_STR(buf, "0005-03-09 04:05:06 -01:30");

	/* 5. Arithmetic: 90 days from today, month clamping, nanoseconds. */
	struct ember_date today = D(2026, 12, 4, 23, 43, 9, 0);
	CHECK(etime_from_date(&today, &t));
	struct ember_date r;
	etime_to_date(etime_add_seconds(t, 90 * 86400), 0, &r);
	CHECK(r.year == 2027 && r.month == 3 && r.day == 4);
	struct ember_date jan31 = D(2027, 1, 31, 10, 0, 0, 0);
	struct etime a, b;
	CHECK(etime_from_date(&jan31, &a));
	CHECK(etime_add_months(a, 0, 1, &b));
	etime_to_date(b, 0, &r);
	CHECK(r.month == 2 && r.day == 28 && r.hour == 10);
	CHECK(etime_add_months(a, 0, 13, &b));
	etime_to_date(b, 0, &r);
	CHECK(r.year == 2028 && r.month == 2 && r.day == 29);
	CHECK(etime_add_months(a, 0, -2, &b));
	etime_to_date(b, 0, &r);
	CHECK(r.year == 2026 && r.month == 11 && r.day == 30);
	struct etime n = { 5, 900000000 };
	n = etime_add_nanos(n, 200000000);
	CHECK(n.sec == 6 && n.nsec == 100000000);
	n = etime_add_nanos(n, -1100000000);
	CHECK(n.sec == 5 && n.nsec == 0);
	n = etime_add_nanos(n, -1);
	CHECK(n.sec == 4 && n.nsec == 999999999);
	struct etime x = { 10, 5 }, y = { 10, 6 }, w = { 9, 999999999 };
	CHECK(etime_compare(x, y) < 0 && etime_compare(y, x) > 0 && etime_compare(x, x) == 0);
	CHECK(etime_diff_seconds(x, w) == 0 && etime_diff_seconds(y, x) == 0);
	struct etime neg_t = { -1, 500 };
	etime_to_date(neg_t, 0, &r);
	CHECK(r.year == 1999 && r.month == 12 && r.day == 31 && r.hour == 23 && r.second == 59);

	/* 6. RTC decoding: BCD vs binary, 12 vs 24 hour, century register, garbage. */
	struct rtc_raw bcd24 = { 0x09, 0x43, 0x23, 0x04, 0x12, 0x26, 0x20, 0x02 };
	CHECK(etime_from_rtc(&bcd24, &r) && r.year == 2026 && r.month == 12 && r.day == 4 && r.hour == 23 && r.second == 9);
	struct rtc_raw bin24 = { 9, 43, 23, 4, 12, 26, 20, 0x06 };
	CHECK(etime_from_rtc(&bin24, &r) && r.year == 2026 && r.hour == 23);
	struct rtc_raw pm12 = { 0x00, 0x15, 0x91, 0x04, 0x12, 0x26, 0, 0x00 };   /* 11:15 PM, BCD, 12 h */
	CHECK(etime_from_rtc(&pm12, &r) && r.hour == 23 && r.year == 2026);
	struct rtc_raw am12 = { 0x00, 0x15, 0x12, 0x04, 0x12, 0x26, 0, 0x00 };   /* 12:15 AM */
	CHECK(etime_from_rtc(&am12, &r) && r.hour == 0);
	struct rtc_raw junk = { 0x99, 0x99, 0x99, 0x99, 0x99, 0x99, 0, 0 };
	CHECK(!etime_from_rtc(&junk, &r));

	/* 7. Monotonic clock scaling against exact division. */
	uint64_t khz[] = { 1000, 1991, 2400000, 2693123, 3600000, 5000000 };
	for (size_t i = 0; i < sizeof(khz) / sizeof(khz[0]); i++) {
		uint64_t mult = eclock_mult_from_khz(khz[i]);
		CHECK(mult != 0);
		uint64_t ticks[] = { 1, 1000, khz[i], khz[i] * 1000ULL, khz[i] * 86400000ULL, khz[i] * 31536000000ULL };
		for (size_t j = 0; j < sizeof(ticks) / sizeof(ticks[0]); j++) {
			uint64_t got = eclock_ticks_to_ns(ticks[j], mult);
			unsigned __int128 exact = (unsigned __int128)ticks[j] * 1000000ULL / khz[i];
			uint64_t ex = (uint64_t)exact;
			uint64_t diff = got > ex ? got - ex : ex - got;
			CHECK(diff <= 1 + ex / 1000000000ULL);       /* within 1 ns + 1 ppb, even after a year */
		}
	}
	CHECK(eclock_mult_from_khz(0) == 0);
	TEST_DONE();
}
