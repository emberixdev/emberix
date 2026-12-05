-- SPDX-License-Identifier: Apache-2.0
-- Small check harness for the core Lua suite. Any failure raises, so the runner stops.
local H = { count = 0 }

function H.ok(cond, what)
  H.count = H.count + 1
  if not cond then error("check failed: " .. what, 2) end
end

function H.eq(got, want, what)
  H.count = H.count + 1
  if got ~= want then
    error(string.format("%s: got %s, want %s", what, tostring(got), tostring(want)), 2)
  end
end

function H.is_nil(v, what)
  H.count = H.count + 1
  if v ~= nil then error(what .. ": expected nil, got " .. tostring(v), 2) end
end

function H.raises(fn, pattern, what)
  H.count = H.count + 1
  local ok, err = pcall(fn)
  if ok then error(what .. ": expected an error, none was raised", 2) end
  if pattern and not tostring(err):find(pattern, 1, true) then
    error(what .. ": error was '" .. tostring(err) .. "', expected to contain '" .. pattern .. "'", 2)
  end
end

function H.done(name)
  print(string.format("  %-24s %4d checks ok", name, H.count))
end

return H
