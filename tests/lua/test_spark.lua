-- SPDX-License-Identifier: Apache-2.0
local H = require("harness")
local spark = require("ember.spark")

-- One table, one vocabulary. The kernel's C table is generated from this file.
H.eq(spark.COUNT, 60, "60 Spark calls")
H.eq(spark.version, 1, "table version")
H.eq(spark.id("file.open"), 15, "file.open is 15")
H.eq(spark.id("time.now"), 35, "time.now is 35")
H.eq(spark.call(15).name, "file.open", "id -> call")
H.eq(spark.call(15).cap, "file", "file.open needs the file capability")
H.eq(spark.call(36).cap, "none", "time.mono needs no capability")
H.eq(spark.call(48).cost, 2, "sys.panic may block")
H.eq(spark.call(49).name, "sys.write", "sys.write is 49")
H.eq(spark.call(49).cap, "none", "writing to your own console needs no capability")
H.eq(spark.call(50).name, "gui.window", "gui.window is 50")
H.eq(spark.call(56).name, "gui.event", "gui.event is 56")
H.eq(spark.call(50).cap, "cup", "a window belongs to the Cup that asked for it")
H.eq(spark.call(56).rets, 2, "an event is a kind and a point")
for i = 50, 56 do
  H.ok(spark.call(i).cap == "cup", "gui call " .. i .. " needs a Cup")
  H.ok(spark.call(i).cost < 2, "gui call " .. i .. " never waits: an app runs inside the frame")
end
H.eq(spark.by_name["gui.colour"].id, 55, "gui.colour sets the colour a rect is filled with")
-- The console group: a program that owns the screen as characters, which is what a text-mode
-- shell is. One at a time, and the keyboard is the person's first: F10 still leaves.
H.eq(spark.call(57).name, "gui.console", "gui.console is 57")
H.eq(spark.call(58).name, "con.write", "con.write is 58")
H.eq(spark.call(59).rets, 2, "a key is a kind and a value")
H.eq(spark.call(60).name, "con.release", "con.release is 60")
for i = 57, 60 do
  H.ok(spark.call(i).cap == "cup", "console call " .. i .. " needs a Cup")
  H.ok(spark.call(i).cost < 2, "console call " .. i .. " never waits")
end
H.eq(spark.COST[0], "constant", "cost names")

H.raises(function() return spark.id("file.teleport") end, "no call named", "unknown call name")
H.raises(function() return spark.call(99) end, "no Spark call has id", "unknown id")

-- Every call is well formed, and every group is one the design names.
local groups, seen = {}, {}
for _, g in ipairs(spark.groups) do groups[g] = true end
for id = 1, spark.COUNT do
  local c = spark.call(id)
  H.eq(c.id, id, "id round trip for " .. id)
  local group = c.name:match("^(%a+)%.")
  H.ok(groups[group], "group '" .. tostring(group) .. "' is declared")
  H.ok(c.args <= 6 and c.rets <= 3, c.name .. " has a sane signature")
  H.ok(c.cost >= 0 and c.cost <= 2, c.name .. " has a known cost class")
  H.ok(not seen[c.name], "no duplicate name " .. c.name)
  seen[c.name] = true
end

-- The error vocabulary: PROHIBITED is the only answer to a denial.
H.eq(spark.error_name(2), "PROHIBITED", "PROHIBITED is error 2")
H.eq(spark.error_name(0), "OK", "OK is error 0")
H.ok(spark.is_ok(0) and not spark.is_ok(2), "is_ok")
H.ok(spark.error_text(2):find("Shape", 1, true) ~= nil, "the PROHIBITED text mentions the Shape")
H.eq(spark.error_name(99), "ERROR_99", "an unknown code still prints")
H.ok(spark.describe(15):find("file.open", 1, true) ~= nil, "describe names the call")

H.done("ember.spark")
