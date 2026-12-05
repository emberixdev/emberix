-- SPDX-License-Identifier: Apache-2.0
local H = require("harness")
local time = require("ember.time")

-- The epoch is a Saturday; Ember Time counts from 2000-01-01 00:00:00 UTC.
local e = time.make(0, 0)
local f = e:fields()
H.eq(f.year, 2000, "epoch year"); H.eq(f.month, 1, "epoch month"); H.eq(f.day, 1, "epoch day")
H.eq(f.weekday, 6, "2000-01-01 is a Saturday")
H.eq(time.make(849744000, 0):format(0), "2026-12-05 00:00:00 UTC", "2026-12-05 from the counter")
H.eq(time.make(849744000, 0):fields().weekday, 6, "2026-12-05 is a Saturday")

-- Fields and counter agree both ways, including leap days.
for _, d in ipairs({ { 2000, 2, 29 }, { 2024, 2, 29 }, { 1900, 3, 1 }, { 2026, 12, 5 }, { 2038, 1, 19 } }) do
  local t = time.date(d[1], d[2], d[3], 13, 45, 7, 250000000, 0)
  local g = t:fields()
  H.eq(g.year, d[1], "roundtrip year"); H.eq(g.month, d[2], "roundtrip month"); H.eq(g.day, d[3], "roundtrip day")
  H.eq(g.hour, 13, "roundtrip hour"); H.eq(g.minute, 45, "roundtrip minute"); H.eq(g.second, 7, "roundtrip second")
  H.eq(g.nanosecond, 250000000, "roundtrip nanosecond")
end

-- An impossible date is refused, never guessed.
local bad, why = time.from_fields({ year = 2026, month = 2, day = 30 })
H.is_nil(bad, "2026-02-30"); H.ok(why:find("no such day", 1, true) ~= nil, "the reason is plain: " .. tostring(why))
H.is_nil(time.from_fields({ year = 2026, month = 13, day = 1 }), "month 13")
H.is_nil(time.from_fields({ year = 2026, month = 1, day = 1, hour = 24 }), "hour 24")
H.is_nil(time.from_fields({ year = 2026, month = 1, day = 1, nanosecond = 1000000000 }), "nanosecond 1e9")
H.is_nil(time.from_fields({ year = 2026, month = 1, day = 1, utc_offset_min = 1440 }), "offset of a full day")

-- Calendar arithmetic clamps to the end of the month instead of rolling over.
H.eq(time.date(2026, 1, 31):add_months(1):format(0), "2026-02-28 00:00:00 UTC", "Jan 31 + 1 month")
H.eq(time.date(2024, 1, 31):add_months(1):format(0), "2024-02-29 00:00:00 UTC", "Jan 31 + 1 month, leap year")
H.eq(time.date(2026, 12, 5):add_days(90):format(0), "2027-03-05 00:00:00 UTC", "90 days from 2026-12-05")
H.eq(time.date(2026, 12, 31, 23, 59, 59):add_seconds(1):format(0), "2027-01-01 00:00:00 UTC", "one second over a year end")
local carry = time.make(0, 999999999):add_nanos(1)
H.eq(carry.sec, 1, "nanosecond carry, seconds"); H.eq(carry.nsec, 0, "nanosecond carry, remainder")

-- Offsets are minutes east of UTC; Cairo is +02:00 and has had no DST since 2023.
H.eq(time.make(849744000, 0):format(120), "2026-12-05 02:00:00 +02:00", "Cairo local time")
H.eq(time.date(2026, 12, 5, 14, 30, 0, 0, 120):fields(120).hour, 14, "fields in a zone")

-- Comparison, subtraction and equality.
local a, b = time.make(100, 5), time.make(100, 6)
H.eq(time.compare(a, b), -1, "compare by nanoseconds")
H.ok(a < b, "operator <"); H.ok(a ~= b, "operator ~="); H.ok(a == time.make(100, 5), "operator ==")
H.eq(time.make(200, 0):diff(time.make(100, 500)), 99, "diff floors")
H.eq(time.make(100, 0) + 5, time.make(105, 0), "etime + seconds")
H.eq(time.make(105, 0) - time.make(100, 0), 5, "etime - etime is seconds")

-- Floats are refused: a fraction of a nanosecond does not exist here.
H.raises(function() return time.make(1.5, 0) end, "integer", "float seconds")
H.raises(function() return time.make(0, 0):add_seconds(0.5) end, "integer", "float add_seconds")
H.ok(time.is_leap_year(2000) and time.is_leap_year(2024), "leap years")
H.ok(not time.is_leap_year(1900) and not time.is_leap_year(2026), "common years")
H.eq(time.days_in_month(2024, 2), 29, "February 2024"); H.eq(time.days_in_month(2026, 2), 28, "February 2026")
H.ok(time.is_etime(time.make(0, 0)), "is_etime")

H.done("ember.time")
