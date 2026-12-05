-- SPDX-License-Identifier: Apache-2.0
local H = require("harness")
local spark = require("ember.spark")
local apimap = require("ember.apimap")

-- The maps this tree ships, loaded through the same code the Shape Manager will use.
local win, why = apimap.load("core/lua/maps/win32.lua")
H.ok(win ~= nil, "win32 map loads: " .. tostring(why))
H.eq(win.count, 34, "34 Win32 calls")
H.eq(win.name, "Win32", "map name")
H.eq(win.api, "win32", "api name")

local r = apimap.resolve(win, "CreateFileW")
H.ok(r ~= nil, "CreateFileW is mapped")
H.eq(r.action, apimap.ACTION.route, "CreateFileW routes")
H.eq(r.spark, spark.id("file.open"), "CreateFileW -> Spark file.open")
H.eq(r.detail, "file.open", "the detail names the Spark call")
H.eq(apimap.resolve(win, "createfilew").spark, spark.id("file.open"), "names fold case")
H.eq(apimap.resolve(win, "RegSetValueExW").spark, spark.id("setting.set"), "the registry is /Settings")

local tick = apimap.resolve(win, "GetTickCount64")
H.eq(tick.action, apimap.ACTION.synthesize, "GetTickCount64 is a stand-in")
H.eq(tick.detail, "cup-clock", "its provider")
H.eq(tick.spark, 0, "a stand-in is not a Spark call")

local deny = apimap.resolve(win, "OpenProcess")
H.eq(deny.action, apimap.ACTION.deny, "OpenProcess is denied")
H.ok(#deny.detail > 10, "the deny reason is written out: " .. deny.detail)
H.is_nil(apimap.resolve(win, "NtSetInformationThread"), "an unknown call is not mapped")

local posix = assert(apimap.load("core/lua/maps/posix.lua"))
H.eq(posix.count, 32, "32 POSIX calls")
H.eq(apimap.resolve(posix, "fork").spark, spark.id("cup.create"), "fork -> cup.create")
H.eq(apimap.resolve(posix, "execve").spark, spark.id("cup.start"), "execve -> cup.start")
H.eq(apimap.resolve(posix, "ptrace").action, apimap.ACTION.deny, "ptrace is denied")
H.eq(apimap.resolve(posix, "getrandom").detail, "cup-random", "getrandom is a cup-local stand-in")

-- Every route must name a call that exists.
for _, file in ipairs({ "core/lua/maps/win32.lua", "core/lua/maps/posix.lua" }) do
  local m = assert(apimap.load(file))
  for _, key in ipairs(m.order) do
    local e = m.entries[key]
    H.ok(e.action >= 0 and e.action <= 2, file .. ": known action for " .. e.name)
    if e.action == apimap.ACTION.route then
      H.eq(spark.call(e.spark).name, e.detail, file .. ": " .. e.name .. " names its Spark call")
    end
  end
end

-- Broken maps are refused with a reason, and a map file cannot run code.
local bad = {
  { 'map = { name = "X", version = 2, api = "x", calls = { { name = "a", action = "deny" } } }', "version" },
  { 'map = { name = "X", version = 1, api = "x", calls = { { name = "a", action = "fly" } } }', "action" },
  { 'map = { name = "X", version = 1, api = "x", calls = { { name = "a", action = "route" } } }', "spark" },
  { 'map = { name = "X", version = 1, api = "x", calls = { { name = "a", action = "route", spark = "file.teleport" } } }',
    "not a Spark call" },
  { 'map = { name = "X", version = 1, api = "x", calls = { { name = "a", action = "deny" }, { name = "A", action = "deny" } } }',
    "twice" },
  { 'map = { name = "X", version = 1, api = "x", calls = { { name = "a", action = "synthesize" } } }', "provider" },
}
for _, case in ipairs(bad) do
  local m, err = apimap.loadstring(case[1], "=bad")
  H.is_nil(m, "broken map rejected")
  H.ok(tostring(err):find(case[2], 1, true) ~= nil, "reason mentions '" .. case[2] .. "': " .. tostring(err))
end

local evil = 'map = { name = "X", version = 1, api = "x", calls = { { name = "a", action = "deny" } } }\nos.execute("x")'
local ran, rerr = apimap.loadstring(evil, "=evil")
H.is_nil(ran, "a map that tries to run code is refused")
H.ok(tostring(rerr):find("undeclared variable", 1, true) ~= nil, "the locked environment stopped it: " .. tostring(rerr))

H.done("ember.apimap")
