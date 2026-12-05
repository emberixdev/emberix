-- SPDX-License-Identifier: Apache-2.0
-- ember.unixtime: the ONLY place Unix-style and Windows-style timestamps exist.
-- Ember Time is the system's time; this module converts at the edge, for Shapes that
-- must hand an old-style number to an old-style app. Conversions are exact, no rounding.
local time = require("ember.time")
local M = {}

local UNIX_AT_EMBER_EPOCH = 946684800                 -- 2000-01-01 as seconds since 1970-01-01
local FILETIME_AT_UNIX_EPOCH = 11644473600            -- seconds from 1601-01-01 to 1970-01-01

-- Unix seconds (and nanoseconds) for an etime. Lua integers are 64-bit: no year 2038 problem.
function M.to_unix(t) return t.sec + UNIX_AT_EMBER_EPOCH, t.nsec end
function M.from_unix(sec, nsec) return time.make(sec - UNIX_AT_EMBER_EPOCH, nsec or 0) end

function M.to_unix_ms(t) return (t.sec + UNIX_AT_EMBER_EPOCH) * 1000 + t.nsec // 1000000 end
function M.from_unix_ms(ms) return time.make(ms // 1000 - UNIX_AT_EMBER_EPOCH, ms % 1000 * 1000000) end

-- For apps that still store a signed 32-bit time_t: honest nil + reason outside 1901..2038.
function M.to_unix32(t)
  local s = t.sec + UNIX_AT_EMBER_EPOCH
  if s < -2147483648 or s > 2147483647 then
    return nil, "outside the 32-bit Unix range (1901-12-13 to 2038-01-19)"
  end
  return s
end

-- Windows FILETIME: 100 ns ticks since 1601-01-01 UTC. Truncates to 100 ns (the format's resolution).
local MAX_SEC = (math.maxinteger // 10000000) - FILETIME_AT_UNIX_EPOCH
function M.to_filetime(t)
  local s = t.sec + UNIX_AT_EMBER_EPOCH
  if s + FILETIME_AT_UNIX_EPOCH < 0 or s > MAX_SEC then return nil, "outside the FILETIME range" end
  return (s + FILETIME_AT_UNIX_EPOCH) * 10000000 + t.nsec // 100
end
function M.from_filetime(ft)
  local s = ft // 10000000 - FILETIME_AT_UNIX_EPOCH
  return time.make(s - UNIX_AT_EMBER_EPOCH, ft % 10000000 * 100)
end
return M
