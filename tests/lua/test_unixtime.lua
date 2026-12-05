-- SPDX-License-Identifier: Apache-2.0
local H = require("harness")
local time = require("ember.time")
local unix = require("ember.unixtime")

-- The one place Unix and Windows numbers exist. Conversions are exact.
local t = time.make(849744000, 123456789)                -- 2026-12-05 00:00:00 UTC
local sec, nsec = unix.to_unix(t)
H.eq(sec, 1796428800, "Ember Time -> Unix seconds")
H.eq(nsec, 123456789, "nanoseconds are carried, not rounded")
H.eq(unix.from_unix(1796428800, 123456789):format(0), "2026-12-05 00:00:00 UTC", "Unix -> Ember Time")

H.eq(unix.to_unix_ms(t), 1796428800000 + 123, "milliseconds truncate the sub-millisecond part")
H.eq(unix.from_unix_ms(1796428800123):format(0), "2026-12-05 00:00:00 UTC", "milliseconds back")
H.eq(unix.from_unix_ms(1796428800123).nsec, 123000000, "millisecond remainder is nanoseconds")

-- A signed 32-bit time_t cannot hold everything: say so instead of wrapping.
H.eq(unix.to_unix32(time.make(0, 0)), 946684800, "year 2000 fits in 32 bits")
local v, why = unix.to_unix32(time.date(2040, 1, 1))
H.is_nil(v, "2040 does not fit"); H.ok(why:find("32-bit", 1, true) ~= nil, "the reason names the range")
H.eq(unix.to_unix32(time.date(2038, 1, 19)), 2147472000, "the last day that fits")

-- FILETIME: 100 ns ticks since 1601-01-01, the format Windows apps still ask for.
H.eq(unix.to_filetime(time.make(849744000, 0)), 134409024000000000, "2026-12-05 as FILETIME")
H.eq(unix.from_filetime(134409024000000000):format(0), "2026-12-05 00:00:00 UTC", "FILETIME back")
H.eq(unix.from_filetime(134409024000000001).nsec, 100, "one FILETIME tick is 100 ns")
H.eq(unix.to_filetime(time.make(849744000, 150)), 134409024000000001, "truncation to 100 ns")

-- Round trips over a spread of dates.
for _, d in ipairs({ { 1970, 1, 1 }, { 2000, 1, 1 }, { 2026, 12, 5 }, { 2038, 1, 19 }, { 1901, 12, 13 } }) do
  local x = time.date(d[1], d[2], d[3], 6, 7, 8, 900000000, 0)
  local s = unix.to_unix(x)
  H.eq(unix.from_unix(s, x.nsec):format(0), x:format(0), "round trip " .. x:format(0))
end

H.done("ember.unixtime")
