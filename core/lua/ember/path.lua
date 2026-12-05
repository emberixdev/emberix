-- SPDX-License-Identifier: Apache-2.0
-- ember.path: same rules as kernel/route/path.c (separators, ".", "..", case kept, depth/length limits).
local M = {}
M.MAX_LEN, M.MAX_DEPTH = 512, 32

-- Returns the canonical path (no leading or trailing "/") or nil, reason.
function M.normalize(p, backslash)
  if #p > M.MAX_LEN then return nil, "path is longer than 512 bytes" end
  if p:find("[%c]") then return nil, "path contains a control character" end
  if backslash then p = p:gsub("\\", "/") end
  local parts = {}
  for c in (p .. "/"):gmatch("([^/]*)/") do
    if c == ".." then
      if #parts == 0 then return nil, "path uses '..' to climb above the root" end
      parts[#parts] = nil
    elseif c ~= "" and c ~= "." then
      if #parts >= M.MAX_DEPTH then return nil, "path has more than 32 levels" end
      parts[#parts + 1] = c
    end
  end
  return table.concat(parts, "/")
end

function M.join(a, b) if a == "" then return b elseif b == "" then return a end return a .. "/" .. b end
function M.components(p) local t = {} for c in p:gmatch("[^/]+") do t[#t + 1] = c end return t end
function M.fold(p) return (p:gsub("%u", string.lower)) end
return M
