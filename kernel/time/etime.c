/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "etime.h"

#define SECS_PER_DAY 86400LL

bool etime_is_leap_year(int32_t y)
{
	return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

uint8_t etime_days_in_month(int32_t y, uint8_t m)
{
	static const uint8_t dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if (m < 1 || m > 12)
		return 0;
	return (m == 2 && etime_is_leap_year(y)) ? 29 : dm[m - 1];
}

bool ember_date_valid(const struct ember_date *d)
{
	return d->month >= 1 && d->month <= 12 && d->day >= 1 &&
	       d->day <= etime_days_in_month(d->year, d->month) && d->hour < 24 &&
	       d->minute < 60 && d->second < 60 && d->nanosecond < 1000000000u &&
	       d->utc_offset_min > -24 * 60 && d->utc_offset_min < 24 * 60;
}

/* Howard Hinnant's civil-date algorithms, rebased to 2000-01-01. */
static int64_t floor_div(int64_t a, int64_t b)
{
	int64_t q = a / b;
	return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

int64_t etime_days_from_civil(int32_t y, uint8_t m, uint8_t d)
{
	int64_t yy = (int64_t)y - (m <= 2);
	int64_t era = floor_div(yy, 400);
	int64_t yoe = yy - era * 400;
	int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468 - 10957;   /* 10957 = days from 1970-01-01 to 2000-01-01 */
}

void etime_civil_from_days(int64_t days, int32_t *y, uint8_t *m, uint8_t *d)
{
	int64_t z = days + 10957 + 719468;
	int64_t era = floor_div(z, 146097);
	int64_t doe = z - era * 146097;
	int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t yy = yoe + era * 400;
	int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	int64_t mp = (5 * doy + 2) / 153;
	*d = (uint8_t)(doy - (153 * mp + 2) / 5 + 1);
	*m = (uint8_t)(mp < 10 ? mp + 3 : mp - 9);
	*y = (int32_t)(yy + (*m <= 2));
}

bool etime_from_date(const struct ember_date *d, struct etime *out)
{
	if (!ember_date_valid(d))
		return false;
	int64_t days = etime_days_from_civil(d->year, d->month, d->day);
	int64_t local = days * SECS_PER_DAY + d->hour * 3600 + d->minute * 60 + d->second;
	out->sec = local - (int64_t)d->utc_offset_min * 60;
	out->nsec = d->nanosecond;
	return true;
}

void etime_to_date(struct etime t, int16_t off, struct ember_date *o)
{
	int64_t local = t.sec + (int64_t)off * 60;
	int64_t days = floor_div(local, SECS_PER_DAY);
	int64_t rem = local - days * SECS_PER_DAY;
	etime_civil_from_days(days, &o->year, &o->month, &o->day);
	o->hour = (uint8_t)(rem / 3600);
	o->minute = (uint8_t)(rem % 3600 / 60);
	o->second = (uint8_t)(rem % 60);
	o->nanosecond = t.nsec;
	o->utc_offset_min = off;
	/* 2000-01-01 was a Saturday: Monday-based index 5. */
	int64_t wd = (days + 5) % 7;
	if (wd < 0) wd += 7;
	o->weekday = (uint8_t)(wd + 1);
}

struct etime etime_add_seconds(struct etime t, int64_t s)
{
	t.sec += s;
	return t;
}

struct etime etime_add_nanos(struct etime t, int64_t n)
{
	int64_t secs = floor_div(n, 1000000000LL);
	int64_t rem = n - secs * 1000000000LL;
	t.sec += secs;
	uint64_t ns = (uint64_t)t.nsec + (uint64_t)rem;
	if (ns >= 1000000000ULL) {
		ns -= 1000000000ULL;
		t.sec++;
	}
	t.nsec = (uint32_t)ns;
	return t;
}

bool etime_add_months(struct etime t, int16_t off, int32_t months, struct etime *out)
{
	struct ember_date d;
	etime_to_date(t, off, &d);
	int64_t idx = (int64_t)d.year * 12 + (d.month - 1) + months;
	int64_t ny = floor_div(idx, 12);
	if (ny > 1000000 || ny < -1000000)
		return false;
	d.year = (int32_t)ny;
	d.month = (uint8_t)(idx - ny * 12 + 1);
	uint8_t dim = etime_days_in_month(d.year, d.month);
	if (d.day > dim)
		d.day = dim;
	return etime_from_date(&d, out);
}

int etime_compare(struct etime a, struct etime b)
{
	if (a.sec != b.sec)
		return a.sec < b.sec ? -1 : 1;
	if (a.nsec != b.nsec)
		return a.nsec < b.nsec ? -1 : 1;
	return 0;
}

int64_t etime_diff_seconds(struct etime a, struct etime b)
{
	int64_t d = a.sec - b.sec;
	if (a.nsec < b.nsec)
		d--;
	return d;
}

int ember_date_format(const struct ember_date *d, char *buf, size_t size)
{
	int n = ksnprintf(buf, size, "%04d-%02u-%02u %02u:%02u:%02u", (int)d->year, d->month, d->day,
			  d->hour, d->minute, d->second);
	if (d->utc_offset_min == 0)
		return n + ksnprintf(buf + n, size > (size_t)n ? size - (size_t)n : 0, " UTC");
	int off = d->utc_offset_min;
	char sign = off < 0 ? '-' : '+';
	if (off < 0)
		off = -off;
	return n + ksnprintf(buf + n, size > (size_t)n ? size - (size_t)n : 0, " %c%02d:%02d", sign,
			     off / 60, off % 60);
}

static uint8_t bcd(uint8_t v) { return (uint8_t)((v & 0x0F) + (v >> 4) * 10); }

bool etime_from_rtc(const struct rtc_raw *r, struct ember_date *o)
{
	bool binary = r->status_b & 0x04, h24 = r->status_b & 0x02;
	uint8_t sec = r->sec, min = r->min, hr = r->hour, day = r->day, mon = r->month, yr = r->year;
	bool pm = !h24 && (hr & 0x80);
	hr &= 0x7F;
	if (!binary) {
		sec = bcd(sec); min = bcd(min); hr = bcd(hr); day = bcd(day); mon = bcd(mon); yr = bcd(yr);
	}
	if (!h24) {
		hr %= 12;
		if (pm) hr += 12;
	}
	int century = 20;
	if (r->century) {
		century = binary ? r->century : bcd(r->century);
		if (century < 19 || century > 29)
			century = 20;
	}
	memset(o, 0, sizeof(*o));
	o->year = century * 100 + yr;
	o->month = mon; o->day = day; o->hour = hr; o->minute = min; o->second = sec;
	return ember_date_valid(o);
}

uint64_t eclock_mult_from_khz(uint64_t khz)
{
	if (!khz)
		return 0;
	return (1000000ULL << 40) / khz;       /* ns per tick, 24.40 fixed point */
}
