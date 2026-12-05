-- SPDX-License-Identifier: Apache-2.0
-- ember.apimap: foreign API calls -> Spark calls, with the manifesto's three answers.
--
-- A Shape decides what a Cup sees of the FILESYSTEM. An API map decides what it sees of the
-- SYSTEM CALLS: every entry answers a foreign call name with exactly one of
--   deny        the app gets PROHIBITED, nothing else happens
--   route       the call becomes one Spark call, chosen at compile time
--   synthesize  the call is answered inside the Cup by a named stand-in provider
--
-- The map is data, never code: it is loaded in a locked environment (ember.strict), so a
-- map file cannot do anything but declare. Compiling resolves each `spark` name to its
-- number once, at load; the hot path is one folded-name hash probe and no interpretation.
local spark = require("ember.spark")
local strict = require("ember.strict")

local M = {}

M.ACTION = { deny = 0, route = 1, synthesize = 2 }
M.ACTION_NAME = { [0] = "deny", [1] = "route", [2] = "synthesize" }
M.MAX_CALLS = 512
M.MAX_DETAIL = 96

local function fail(what, why) return nil, what .. ": " .. why end

-- Fold ASCII case only: Windows and POSIX names are ASCII, and a non-ASCII byte is left
-- alone rather than mangled (the same rule as kernel/route/path.c).
local function fold(s) return (s:gsub("%u", string.lower)) end

local function plain(s, max, what)
  if type(s) ~= "string" or #s == 0 or #s > max then
    return nil, what .. ": must be a string of 1 to " .. max .. " bytes"
  end
  if s:find("[%c%s]") then return nil, what .. ": must not contain spaces or control characters" end
  return true
end

-- doc is the table a map file returns: { map = { name=..., api=..., calls={...} } }
function M.compile(doc)
  if type(doc) ~= "table" or type(doc.map) ~= "table" then
    return fail("map", "a map file must define a 'map' table")
  end
  local d = doc.map
  if d.version ~= 1 then return fail("map.version", "must be 1 (the only map version this compiler knows)") end
  local ok, why = plain(d.name, 31, "map.name")
  if ok ~= true then return nil, why end
  ok, why = plain(d.api, 15, "map.api")
  if ok ~= true then return nil, why end
  if type(d.calls) ~= "table" or #d.calls == 0 then
    return fail("map.calls", "must be a list of at least one call")
  end
  if #d.calls > M.MAX_CALLS then
    return fail("map.calls", #d.calls .. " calls is more than the limit of " .. M.MAX_CALLS)
  end

  local entries, order = {}, {}
  for n, e in ipairs(d.calls) do
    local what = "call " .. n
    if type(e) ~= "table" then return fail(what, "must be a table like { name = ..., action = ... }") end
    ok, why = plain(e.name, 95, what .. ".name")
    if ok ~= true then return nil, why end
    what = "call " .. e.name
    local action = M.ACTION[e.action]
    if action == nil then return fail(what, "'action' must be \"deny\", \"route\" or \"synthesize\"") end

    local detail = ""
    if action == M.ACTION.route then
      if type(e.spark) ~= "string" then return fail(what, "a route needs 'spark = \"group.call\"'") end
      local okname, id = pcall(spark.id, e.spark)
      if not okname then return fail(what, e.spark .. " is not a Spark call") end
      detail = e.spark
      e._id = id
    elseif action == M.ACTION.synthesize then
      ok, why = plain(e.provider, 31, what .. ".provider")
      if ok ~= true then return nil, why end
      detail = e.provider
    else
      if e.spark ~= nil or e.provider ~= nil then
        return fail(what, "a deny takes no 'spark' or 'provider'")
      end
      detail = e.reason or "denied by the Shape"
      if type(detail) ~= "string" or #detail == 0 or #detail > M.MAX_DETAIL then
        return fail(what, "the deny reason must be 1 to " .. M.MAX_DETAIL .. " bytes")
      end
    end

    local key = fold(e.name)
    if entries[key] then return fail(what, "is declared twice (names are case-insensitive)") end
    entries[key] = { name = e.name, action = action, spark = e._id or 0, detail = detail }
    order[#order + 1] = key
  end

  -- sorted order makes the compiled table deterministic: same map, same bytes
  table.sort(order)
  return { name = d.name, api = d.api, version = d.version, count = #order, order = order, entries = entries }
end

-- One folded-name probe. Returns { action=, spark=, detail= } or nil for "not in this map",
-- which the Shape turns into a Deny (maps are default-deny, like route tables).
function M.resolve(compiled, name)
  if type(name) ~= "string" then return nil end
  return compiled.entries[fold(name)]
end

function M.action_name(a) return M.ACTION_NAME[a] or "?" end

-- Run a map chunk in a locked environment where the only name it may create is `map`.
-- A map file cannot call anything, read anything or leave anything behind.
local function run(chunk, env, chunkname)
  local ok, err = pcall(chunk)
  if not ok then return nil, (chunkname or "map") .. ": map failed to run: " .. tostring(err) end
  if env.map == nil or env.map == false then
    return nil, (chunkname or "map") .. ": a map file must define a 'map' table"
  end
  return M.compile({ map = env.map })
end

function M.load(path)
  local env = strict.environment({ map = false })
  local chunk, err = loadfile(path, "t", env)
  if not chunk then return nil, "cannot load map: " .. tostring(err) end
  return run(chunk, env, path)
end

function M.loadstring(src, chunkname)
  local env = strict.environment({ map = false })
  local chunk, err = load(src, chunkname or "=map", "t", env)
  if not chunk then return nil, "cannot load map: " .. tostring(err) end
  return run(chunk, env, chunkname)
end

return M
