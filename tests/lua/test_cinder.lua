-- SPDX-License-Identifier: Apache-2.0
local H = require("harness")
local time = require("ember.time")

local function read(p)
  local f = assert(io.open(p, "rb"))
  local s = f:read("a")
  f:close()
  return s
end

-- What the compiler produced for the two system scripts that ship with this tree.
local clock = read("build/cinder/clock.lua")
H.ok(clock:find("__spark(35", 1, true) ~= nil, "spark.time.now compiled to __spark(35")
H.ok(clock:find("__spark(36", 1, true) ~= nil, "spark.time.mono compiled to __spark(36")
H.ok(clock:find("spark.", 1, true) == nil, "no Spark name survives compilation")
H.ok(clock:find("(1 * 1000000000)", 1, true) ~= nil, "1s compiled to nanoseconds")
H.ok(clock:find("__date(2026, 12, 5, 0, 0, 0, 0, 0)", 1, true) ~= nil, "the date literal compiled")

-- Run it with the runtime a Cup would provide: say, the core modules, and a Spark stub.
local function run(source, answers)
  local out = {}
  local env = {
    say = function(s) out[#out + 1] = s end,
    time = time,
    unix = require("ember.unixtime"),
    path = require("ember.path"),
    __date = function(...) return time.date(...) end,
    __spark = function(id, ...)
      local a = answers[id]
      if not a then error("unexpected Spark call " .. id) end
      return a(...)
    end,
  }
  assert(load(source, "=script", "t", env))()
  return out
end

local now, mono = function() return 849744000, 0 end, function() return 5000000000 end
local out = run(clock, { [35] = now, [36] = mono })
H.eq(#out, 4, "clock prints four lines")
H.eq(out[1], "now        2026-12-05 02:00:00 +02:00", "the clock, in Cairo time")
H.eq(out[2], "in 90 days 2027-03-05 02:00:00 +02:00", "90 days from now")
H.eq(out[3], "up for     5 s", "uptime from time.mono")
H.eq(out[4], "scripted   2026-12-05 00:00:00 UTC", "the date literal at run time")

local report = run(read("build/cinder/boot-report.lua"), { [35] = now, [36] = mono })
H.eq(#report, 6, "boot report prints six lines")
H.eq(report[4], "Uptime      5 s", "uptime")
H.eq(report[5], "Documents   /Home/Sam/Documents", "path.normalize through the shared module")
H.eq(report[6], "Undo window 300 s", "5min is 300 seconds")

H.done("cinder")
