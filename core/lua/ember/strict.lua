-- SPDX-License-Identifier: Apache-2.0
-- ember.strict: system scripts run in a locked environment. Reading or creating an undeclared
-- global is an error with a clear message, so a typo never silently becomes nil.
local M = {}
function M.environment(base)
  local env, declared = {}, {}
  for k, v in pairs(base or {}) do env[k] = v; declared[k] = true end
  return setmetatable(env, {
    __index = function(_, k) error("undeclared variable '" .. tostring(k) .. "' (use let)", 2) end,
    __newindex = function(t, k, v)
      if not declared[k] then error("assignment to undeclared global '" .. tostring(k) .. "' (use let)", 2) end
      rawset(t, k, v)
    end,
  })
end
return M
