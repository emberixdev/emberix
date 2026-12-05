-- SPDX-License-Identifier: Apache-2.0
-- ember.time: Ember Time for scripts. Same model and same algorithms as kernel/time/etime.c.
--   field view  : { year, month, day, hour, minute, second, nanosecond, weekday, utc_offset_min }
--   stored view : an etime { sec, nsec }, exact seconds + nanoseconds since 2000-01-01 00:00:00 UTC
-- No leap seconds. Weekday: 1 = Monday .. 7 = Sunday. All fields are integers; floats are refused.
local M = {}

local ET = {}
ET.__index = ET
local DIM = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 }

local function int(v, what)
  if math.type(v) ~= "integer" then error(what .. " must be an integer, got " .. tostring(v), 3) end
  return v
end

function M.is_leap_year(y) return (y % 4 == 0 and y % 100 ~= 0) or y % 400 == 0 end

function M.days_in_month(y, m)
  if m < 1 or m > 12 then return 0 end
  if m == 2 and M.is_leap_year(y) then return 29 end
  return DIM[m]
end

function M.days_from_civil(y, m, d)
  if m <= 2 then y = y - 1 end
  local era = y // 400
  local yoe = y - era * 400
  local mp = (m > 2) and (m - 3) or (m + 9)
  local doy = (153 * mp + 2) // 5 + d - 1
  local doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
  return era * 146097 + doe - 719468 - 10957
end

function M.civil_from_days(days)
  local z = days + 10957 + 719468
  local era = z // 146097
  local doe = z - era * 146097
  local yoe = (doe - doe // 1460 + doe // 36524 - doe // 146096) // 365
  local y = yoe + era * 400
  local doy = doe - (365 * yoe + yoe // 4 - yoe // 100)
  local mp = (5 * doy + 2) // 153
  local d = doy - (153 * mp + 2) // 5 + 1
  local m = (mp < 10) and (mp + 3) or (mp - 9)
  if m <= 2 then y = y + 1 end
  return y, m, d
end

local function make(sec, nsec) return setmetatable({ sec = sec, nsec = nsec }, ET) end
M.make = function(sec, nsec) return make(int(sec, "sec"), int(nsec or 0, "nsec")) end

-- Fields -> etime. Returns nil, reason for an impossible date (never guesses).
function M.from_fields(f)
  local y, mo, d = int(f.year, "year"), int(f.month, "month"), int(f.day, "day")
  local h, mi, s = int(f.hour or 0, "hour"), int(f.minute or 0, "minute"), int(f.second or 0, "second")
  local ns, off = int(f.nanosecond or 0, "nanosecond"), int(f.utc_offset_min or 0, "utc_offset_min")
  if mo < 1 or mo > 12 then return nil, "month must be 1 to 12" end
  if d < 1 or d > M.days_in_month(y, mo) then return nil, "no such day in that month" end
  if h < 0 or h > 23 or mi < 0 or mi > 59 or s < 0 or s > 59 then return nil, "time of day out of range" end
  if ns < 0 or ns > 999999999 then return nil, "nanosecond out of range" end
  if off <= -1440 or off >= 1440 then return nil, "utc offset must be within one day" end
  local local_s = M.days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s
  return make(local_s - off * 60, ns)
end

-- Positional form, used by Cinder date literals: errors instead of returning nil.
function M.date(y, mo, d, h, mi, s, ns, off)
  local t, why = M.from_fields({ year = y, month = mo, day = d, hour = h, minute = mi, second = s,
                                 nanosecond = ns, utc_offset_min = off })
  if not t then error("invalid date: " .. why, 2) end
  return t
end

function ET:fields(off)
  off = int(off or 0, "utc offset")
  local loc = self.sec + off * 60
  local days = loc // 86400
  local rem = loc - days * 86400
  local y, m, d = M.civil_from_days(days)
  return { year = y, month = m, day = d, hour = rem // 3600, minute = rem % 3600 // 60, second = rem % 60,
           nanosecond = self.nsec, utc_offset_min = off, weekday = (days + 5) % 7 + 1 }
end

function ET:add_seconds(n) return make(self.sec + int(n, "seconds"), self.nsec) end
function ET:add_days(n) return make(self.sec + int(n, "days") * 86400, self.nsec) end
function ET:add_nanos(n)
  n = int(n, "nanoseconds")
  local total = self.nsec + n
  return make(self.sec + total // 1000000000, total % 1000000000)
end

-- Calendar months in a zone; the day clamps to the end of the month (Jan 31 + 1 = Feb 28/29).
function ET:add_months(n, off)
  local f = self:fields(off)
  local idx = f.year * 12 + (f.month - 1) + int(n, "months")
  f.year = idx // 12
  f.month = idx % 12 + 1
  local dim = M.days_in_month(f.year, f.month)
  if f.day > dim then f.day = dim end
  return assert(M.from_fields(f))
end

function ET:diff(other)             -- seconds, floored, self - other
  local d = self.sec - other.sec
  if self.nsec < other.nsec then d = d - 1 end
  return d
end

function ET:format(off)
  local f = self:fields(off)
  local s = string.format("%04d-%02d-%02d %02d:%02d:%02d", f.year, f.month, f.day, f.hour, f.minute, f.second)
  if f.utc_offset_min == 0 then return s .. " UTC" end
  local o = math.abs(f.utc_offset_min)
  return string.format("%s %s%02d:%02d", s, f.utc_offset_min < 0 and "-" or "+", o // 60, o % 60)
end

function M.compare(a, b)
  if a.sec ~= b.sec then return a.sec < b.sec and -1 or 1 end
  if a.nsec ~= b.nsec then return a.nsec < b.nsec and -1 or 1 end
  return 0
end

ET.__eq = function(a, b) return M.compare(a, b) == 0 end
ET.__lt = function(a, b) return M.compare(a, b) < 0 end
ET.__le = function(a, b) return M.compare(a, b) <= 0 end
ET.__tostring = function(t) return t:format(0) end
ET.__add = function(a, b)
  if getmetatable(a) == ET then return a:add_seconds(b) end
  return b:add_seconds(a)
end
ET.__sub = function(a, b)
  if getmetatable(b) == ET then return a:diff(b) end      -- etime - etime = seconds
  return a:add_seconds(-int(b, "seconds"))                -- etime - seconds = etime
end

M.SECOND, M.MINUTE, M.HOUR, M.DAY = 1, 60, 3600, 86400
function M.is_etime(v) return getmetatable(v) == ET end
return M
