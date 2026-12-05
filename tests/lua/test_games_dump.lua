-- SPDX-License-Identifier: Apache-2.0
-- The three games as Cinder wrote them, against the C twin the desktop runs: the same seeds, the
-- same keys, and after every key the same canonical state line. tests/gamesdump.c writes the C
-- side to build/gen/games_dump_c.txt (make test builds and runs it first); this reproduces the
-- lines from the Cinder modules and compares them one by one.
local H = require("harness")

local mines = dofile("build/cinder/games/mines.lua")
local snake = dofile("build/cinder/games/snake.lua")
local lights = dofile("build/cinder/games/lights.lua")

local seeds = { 1, 7, 42 }
-- The same three strings live in tests/gamesdump.c; the space is a reveal press.
local keys = { "sdddfwa  ddffrs  w", "ddwwssaa ddddsswwaa  r", "ss  dd  ww  aa    r" }
local mods = { mines, snake, lights }

local f = io.open("build/gen/games_dump_c.txt", "r")
H.ok(f ~= nil, "the C dump exists (build/tests/gamesdump writes it)")
local want = {}
if f then
  for line in f:lines() do
    want[#want + 1] = line
  end
  f:close()
end

local step = 0
local function compare(got, what)
  step = step + 1
  H.ok(want[step] ~= nil, "the C side wrote a line for " .. what)
  H.eq(got, want[step], what)
end

for s = 1, #seeds do
  for k = 1, #mods do
    local m = mods[k]
    local g = m.new(seeds[s])
    compare(m.dump(g), string.format("seed %d, game %d, start", seeds[s], k))
    local ks = keys[k]
    for i = 1, #ks do
      local c = ks:sub(i, i)
      m.key(g, c)
      compare(m.dump(g), string.format("seed %d, game %d, after '%s'", seeds[s], k, c))
    end
  end
end
H.eq(step, #want, "the C side wrote exactly as many lines as the Cinder side")

H.done("test_games_dump")
