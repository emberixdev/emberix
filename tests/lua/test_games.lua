-- SPDX-License-Identifier: Apache-2.0
-- The three games as Cinder wrote them, on a real Lua 5.4 (through lupa): the same rules
-- tests/test_games.c checks against the C twin the desktop runs today.
local H = require("harness")

local mines = dofile("build/cinder/games/mines.lua")
local snake = dofile("build/cinder/games/snake.lua")
local lights = dofile("build/cinder/games/lights.lua")

local function at(x, y)
  return y * mines.W + x + 1
end

local function mine_count(g)
  local n = 0
  for i = 1, mines.W * mines.H do
    if g.mine[i] then n = n + 1 end
  end
  return n
end

-- ---------- Minesweeper ----------

-- The first click is safe, for every seed: no mine on it and none around it.
for seed = 1, 40 do
  local g = mines.new(seed)
  H.ok(not g.placed, "no mines before the first click")
  H.eq(mine_count(g), 0, "an empty board before the first click")
  mines.key(g, " ")
  H.ok(g.placed, "the first click places the mines")
  H.ok(not g.dead, "the first click is never a mine")
  H.eq(mine_count(g), mines.MINES, "ten mines, seed " .. seed)
  H.eq(mines.adj(g, 4, 4), 0, "nothing next to the first click is a mine")
  H.ok(g.open[at(4, 4)], "the first click is opened")
end

-- Clearing every cell that is not a mine wins, and the count is exact.
local g = mines.new(7)
mines.key(g, " ")                       -- places the mines
for y = 0, mines.H - 1 do
  for x = 0, mines.W - 1 do
    if not g.mine[at(x, y)] then
      while g.cx > x do mines.key(g, "a") end
      while g.cx < x do mines.key(g, "d") end
      while g.cy > y do mines.key(g, "w") end
      while g.cy < y do mines.key(g, "s") end
      mines.key(g, " ")
      H.ok(not g.dead, "no safe cell is a mine")
    end
  end
end
H.ok(g.won, "clearing every safe cell wins")
H.eq(g.opened, mines.W * mines.H - mines.MINES, "71 cells opened")
H.ok(#mines.status(g) > 0, "the won board says so")

-- A flag counts, unflags, and stops the cell being opened.
local f = mines.new(11)
while f.cx > 3 do mines.key(f, "a") end
while f.cy > 3 do mines.key(f, "w") end
mines.key(f, "f")
H.eq(f.flags, 1, "one flag")
H.ok(f.flag[at(3, 3)], "the flag is on the cell")
mines.key(f, " ")
H.ok(not f.open[at(3, 3)], "a flagged cell is not opened")
mines.key(f, "f")
H.eq(f.flags, 0, "unflagging")

-- Opening a mine loses and shows them all.
local d = mines.new(3)
mines.key(d, " ")
local mx, my = -1, -1
for y = 0, mines.H - 1 do
  for x = 0, mines.W - 1 do
    if d.mine[at(x, y)] and mx < 0 then mx, my = x, y end
  end
end
H.ok(mx >= 0, "a mine was placed")
while d.cx > mx do mines.key(d, "a") end
while d.cx < mx do mines.key(d, "d") end
while d.cy > my do mines.key(d, "w") end
while d.cy < my do mines.key(d, "s") end
mines.key(d, " ")
H.ok(d.dead, "opening a mine loses")
for y = 0, mines.H - 1 do
  for x = 0, mines.W - 1 do
    if d.mine[at(x, y)] then H.ok(d.open[at(x, y)], "the lost board shows every mine") end
  end
end
local before = d.opened
mines.key(d, " ")
H.eq(d.opened, before, "a dead board ignores the keys")
mines.key(d, "r")
H.ok(not d.dead and not d.won and d.opened == 0 and not d.placed, "r starts again")

-- ---------- Snake ----------

local s = snake.new(5)
H.eq(s.len, 3, "the snake starts three long")
local hx, hy = s.bx[1], s.by[1]
snake.key(s, "d")
H.eq(s.bx[1], hx + 1, "the head moves right")
H.eq(s.by[1], hy, "and not up or down")
H.eq(s.steps, 1, "one step")
H.eq(s.bx[2], hx, "the tail follows")
snake.key(s, "a")
H.eq(s.dx, 1, "turning back into your own neck is refused")

local w = snake.new(5)
for _ = 1, snake.W + 4 do
  if not w.dead then snake.key(w, "d") end
end
H.ok(w.dead, "the wall ends the run")
H.ok(#snake.status(w) > 0, "the dead snake says so")
snake.key(w, "r")
H.ok(not w.dead and w.len == 3 and w.score == 0, "r starts again")

for seed = 1, 20 do
  local n = snake.new(seed)
  local on_body = false
  for i = 1, n.len do
    if n.bx[i] == n.fx and n.by[i] == n.fy then on_body = true end
  end
  H.ok(not on_body, "food is never under the snake, seed " .. seed)
  H.ok(n.fx >= 0 and n.fx < snake.W and n.fy >= 0 and n.fy < snake.H, "food is on the board")
end

-- Eating grows the snake and scores.
local e = snake.new(9)
local len0 = e.len
for _ = 1, 400 do
  if e.score > 0 or e.dead then break end
  if e.bx[1] < e.fx then snake.key(e, "d")
  elseif e.bx[1] > e.fx then snake.key(e, "a")
  elseif e.by[1] < e.fy then snake.key(e, "s")
  elseif e.by[1] > e.fy then snake.key(e, "w") end
end
H.eq(e.score, 10, "eating scores ten")
H.eq(e.len, len0 + 1, "eating grows the snake by one")

-- ---------- Lights Out ----------

local function press_board(on, x, y)
  local dx = { 0, -1, 1, 0, 0 }
  local dy = { 0, 0, 0, -1, 1 }
  for i = 1, 5 do
    local nx, ny = x + dx[i], y + dy[i]
    if nx >= 0 and nx < lights.W and ny >= 0 and ny < lights.H then
      local k = ny * lights.W + nx + 1
      on[k] = not on[k]
    end
  end
end

-- The chase: try the 32 first-row press patterns and work down. Any solvable 5x5 board is
-- solved by one of them, so this both proves the scramble is solvable and finds the presses.
local function chase(g)
  for mask = 0, 31 do
    local on = {}
    for i = 1, lights.W * lights.H do on[i] = g.on[i] end
    local press = {}
    for x = 0, lights.W - 1 do
      if ((mask >> x) & 1) == 1 then
        press_board(on, x, 0)
        press[0 * lights.W + x + 1] = true
      end
    end
    for y = 1, lights.H - 1 do
      for x = 0, lights.W - 1 do
        if on[(y - 1) * lights.W + x + 1] then
          press_board(on, x, y)
          press[y * lights.W + x + 1] = true
        end
      end
    end
    local off = true
    for i = 1, lights.W * lights.H do
      if on[i] then off = false end
    end
    if off then return press end
  end
  return nil
end

for seed = 1, 12 do
  local l = lights.new(seed)
  H.ok(not lights.solved(l), "a puzzle never starts solved, seed " .. seed)
  H.ok(chase(l) ~= nil, "the scramble is solvable, seed " .. seed)
  H.eq(l.moves, 0, "no presses yet")
end

local l = lights.new(4)
local snapshot = {}
for i = 1, lights.W * lights.H do snapshot[i] = l.on[i] end
while l.cx > 2 do lights.key(l, "a") end
while l.cy > 2 do lights.key(l, "w") end
lights.key(l, " ")
H.eq(l.moves, 1, "one press")
H.ok(l.on[2 * lights.W + 2 + 1] ~= snapshot[2 * lights.W + 2 + 1], "the cell flipped")
H.ok(l.on[1 * lights.W + 2 + 1] ~= snapshot[1 * lights.W + 2 + 1], "its neighbour flipped")
lights.key(l, " ")
local same = true
for i = 1, lights.W * lights.H do
  if l.on[i] ~= snapshot[i] then same = false end
end
H.ok(same, "pressing the same cell again undoes it")
H.eq(l.moves, 2, "two presses")

local play = lights.new(6)
local press = chase(play)
H.ok(press ~= nil, "a solution was found")
for y = 0, lights.H - 1 do
  for x = 0, lights.W - 1 do
    if press[y * lights.W + x + 1] then
      while play.cx > x do lights.key(play, "a") end
      while play.cx < x do lights.key(play, "d") end
      while play.cy > y do lights.key(play, "w") end
      while play.cy < y do lights.key(play, "s") end
      lights.key(play, " ")
    end
  end
end
H.ok(lights.solved(play), "playing the found presses solves the board")
H.ok(#lights.status(play) > 0, "the solved board says so")

-- The same seed is the same game, every time: that is what makes the tests above repeatable.
local a, b = mines.new(99), mines.new(99)
mines.key(a, " ")
mines.key(b, " ")
local same_board = true
for i = 1, mines.W * mines.H do
  if a.mine[i] ~= b.mine[i] then same_board = false end
end
H.ok(same_board, "one seed, one board")

H.done("games")
