-- SPDX-License-Identifier: Apache-2.0
-- ember.spark: the Spark interface, defined ONCE for the whole system.
--
-- The manifesto standardizes "the Spark interface: the minimal set of kernel primitives
-- that every Shape routes to". This file is that set. tools/sparkgen.py reads the two
-- literals below and generates the kernel's C table and its id header, so a script, a
-- Shape, an API map and the kernel all name the same call with the same number. If this
-- file and the kernel ever disagree, the build fails: there is no second list to edit.
--
-- Fields of a call:
--   id    stable number, 1..N, never reused (a compiled script keeps working forever)
--   name  group.action, lower case, the only spelling scripts may use
--   args  how many arguments the call takes (0..6; more means the design is wrong)
--   rets  how many values it returns
--   cost  0 constant, 1 path (one lookup per path level), 2 block (may wait)
--   cap   the capability a Cup must hold: none, cup, mem, file, setting, message, time, device
--
-- Rules this table follows (checked by tools/sparkgen.py --check and tests/test_spark.c):
--   * the group is the first part of the name, and it is one of the eight below
--   * ids are contiguous from 1 and in group order, so the table can be searched and
--     printed in a stable order
--   * no call allocates on the hot path; anything that could wait is cost 2 and is
--     allowed to return SPARK_E_AGAIN
--   * a call appears here only when the kernel will implement it; planned calls live in
--     docs/SPARK.md under "planned", not in this table
local M = {}

M.version = 1
M.groups = { "cup", "mem", "file", "setting", "message", "time", "device", "route", "sys", "gui",
             "con" }

M.calls = {
  { id = 1,  name = "cup.create",     args = 1, rets = 1, cost = 2, cap = "cup" },
  { id = 2,  name = "cup.start",      args = 1, rets = 1, cost = 2, cap = "cup" },
  { id = 3,  name = "cup.exit",       args = 1, rets = 0, cost = 0, cap = "cup" },
  { id = 4,  name = "cup.wait",       args = 2, rets = 1, cost = 2, cap = "cup" },
  { id = 5,  name = "cup.signal",     args = 2, rets = 0, cost = 0, cap = "cup" },
  { id = 6,  name = "cup.self",       args = 0, rets = 1, cost = 0, cap = "none" },
  { id = 7,  name = "cup.limit",      args = 3, rets = 0, cost = 0, cap = "cup" },
  { id = 8,  name = "cup.grant",      args = 3, rets = 0, cost = 1, cap = "cup" },
  { id = 9,  name = "cup.revoke",     args = 2, rets = 0, cost = 1, cap = "cup" },

  { id = 10, name = "mem.map",        args = 3, rets = 1, cost = 1, cap = "mem" },
  { id = 11, name = "mem.unmap",      args = 2, rets = 0, cost = 1, cap = "mem" },
  { id = 12, name = "mem.protect",    args = 3, rets = 0, cost = 1, cap = "mem" },
  { id = 13, name = "mem.share",      args = 2, rets = 1, cost = 2, cap = "mem" },
  { id = 14, name = "mem.info",       args = 1, rets = 1, cost = 0, cap = "mem" },

  { id = 15, name = "file.open",      args = 3, rets = 1, cost = 1, cap = "file" },
  { id = 16, name = "file.close",     args = 1, rets = 0, cost = 0, cap = "file" },
  { id = 17, name = "file.read",      args = 4, rets = 1, cost = 2, cap = "file" },
  { id = 18, name = "file.write",     args = 4, rets = 1, cost = 2, cap = "file" },
  { id = 19, name = "file.seek",      args = 3, rets = 1, cost = 0, cap = "file" },
  { id = 20, name = "file.stat",      args = 2, rets = 1, cost = 1, cap = "file" },
  { id = 21, name = "file.list",      args = 3, rets = 1, cost = 2, cap = "file" },
  { id = 22, name = "file.make",      args = 2, rets = 0, cost = 1, cap = "file" },
  { id = 23, name = "file.remove",    args = 2, rets = 0, cost = 1, cap = "file" },
  { id = 24, name = "file.rename",    args = 3, rets = 0, cost = 1, cap = "file" },
  { id = 25, name = "file.sync",      args = 1, rets = 0, cost = 2, cap = "file" },

  { id = 26, name = "setting.get",    args = 2, rets = 2, cost = 1, cap = "setting" },
  { id = 27, name = "setting.set",    args = 3, rets = 0, cost = 1, cap = "setting" },
  { id = 28, name = "setting.list",   args = 2, rets = 1, cost = 1, cap = "setting" },
  { id = 29, name = "setting.layer",  args = 2, rets = 1, cost = 1, cap = "setting" },
  { id = 30, name = "setting.undo",   args = 2, rets = 0, cost = 1, cap = "setting" },

  { id = 31, name = "message.send",   args = 3, rets = 1, cost = 2, cap = "message" },
  { id = 32, name = "message.recv",   args = 3, rets = 1, cost = 2, cap = "message" },
  { id = 33, name = "message.ring",   args = 2, rets = 1, cost = 2, cap = "message" },
  { id = 34, name = "message.close",  args = 1, rets = 0, cost = 0, cap = "message" },

  { id = 35, name = "time.now",       args = 0, rets = 2, cost = 0, cap = "time" },
  { id = 36, name = "time.mono",      args = 0, rets = 1, cost = 0, cap = "none" },
  { id = 37, name = "time.sleep",     args = 2, rets = 0, cost = 2, cap = "none" },
  { id = 38, name = "time.timer",     args = 2, rets = 1, cost = 1, cap = "time" },
  { id = 39, name = "time.zone",      args = 1, rets = 1, cost = 1, cap = "time" },

  { id = 40, name = "device.open",    args = 2, rets = 1, cost = 1, cap = "device" },
  { id = 41, name = "device.ioctl",   args = 3, rets = 2, cost = 2, cap = "device" },
  { id = 42, name = "device.close",   args = 1, rets = 0, cost = 0, cap = "device" },
  { id = 43, name = "device.list",    args = 1, rets = 1, cost = 2, cap = "device" },

  { id = 44, name = "route.decide",   args = 3, rets = 3, cost = 1, cap = "none" },
  { id = 45, name = "route.explain",  args = 2, rets = 1, cost = 1, cap = "none" },

  { id = 46, name = "sys.info",       args = 1, rets = 1, cost = 0, cap = "none" },
  { id = 47, name = "sys.bench",      args = 2, rets = 1, cost = 2, cap = "none" },
  { id = 48, name = "sys.panic",      args = 1, rets = 0, cost = 2, cap = "none" },
  { id = 49, name = "sys.write",      args = 2, rets = 1, cost = 2, cap = "none" },

  -- The gui group is how an app owns a window: the smallest set that lets a Cinder app draw
  -- and be clicked. A window handle is a small positive number, the same one the desktop uses;
  -- nothing here can draw outside the window's content rectangle, and nothing blocks: an app
  -- runs inside the desktop's frame, so a call that waited would freeze the desktop with it.
  { id = 50, name = "gui.window",     args = 4, rets = 1, cost = 1, cap = "cup" },
  { id = 51, name = "gui.close",      args = 1, rets = 0, cost = 1, cap = "cup" },
  { id = 52, name = "gui.clear",      args = 1, rets = 0, cost = 0, cap = "cup" },
  { id = 53, name = "gui.rect",       args = 5, rets = 0, cost = 1, cap = "cup" },
  { id = 54, name = "gui.text",       args = 5, rets = 0, cost = 1, cap = "cup" },
  { id = 55, name = "gui.colour",     args = 2, rets = 0, cost = 0, cap = "cup" },
  { id = 56, name = "gui.event",      args = 2, rets = 2, cost = 1, cap = "cup" },

  -- The console group: a program that owns the whole screen as characters instead of a window.
  -- One console at a time, owned by one Cup; a second ask gets 0. The keyboard goes to the
  -- console while it is owned, and Ctrl+Alt+F10 is the kernel's escape whatever the program does,
  -- so a console program can never
  -- take the machine away from the person at it. A Cup that dies holding one loses it.
  { id = 57, name = "gui.console",    args = 4, rets = 1, cost = 1, cap = "cup" },
  { id = 58, name = "con.write",      args = 3, rets = 1, cost = 1, cap = "cup" },
  { id = 59, name = "con.key",        args = 2, rets = 2, cost = 1, cap = "cup" },
  { id = 60, name = "con.release",    args = 1, rets = 0, cost = 1, cap = "cup" },
}

-- The one error vocabulary. PROHIBITED is the manifesto's clean denial; nothing else is
-- ever returned for a denied request, so an app can tell policy from failure.
M.errors = {
  { id = 0,  name = "OK",          text = "the call succeeded" },
  { id = 1,  name = "INVALID",     text = "a bad argument: wrong type, range or alignment" },
  { id = 2,  name = "PROHIBITED",  text = "the Cup's Shape denies this request" },
  { id = 3,  name = "BAD_HANDLE",  text = "the handle is not one this Cup holds" },
  { id = 4,  name = "NO_MEMORY",   text = "no memory is available for this request" },
  { id = 5,  name = "NOT_FOUND",   text = "the named file, setting or device does not exist" },
  { id = 6,  name = "EXISTS",      text = "the name is already taken" },
  { id = 7,  name = "BUSY",        text = "the resource is in use by someone else" },
  { id = 8,  name = "AGAIN",       text = "nothing is ready yet; ask again later" },
  { id = 9,  name = "TIMEOUT",     text = "the wait expired before the work finished" },
  { id = 10, name = "TOO_LARGE",   text = "the request is over the size this call allows" },
  { id = 11, name = "NO_SPACE",    text = "the filesystem or setting store is full" },
  { id = 12, name = "UNSUPPORTED", text = "this Emberix build does not provide it" },
  { id = 13, name = "CANCELLED",   text = "the work was cancelled" },
  { id = 14, name = "INTERRUPTED", text = "a signal interrupted the wait" },
  { id = 15, name = "NOT_EMPTY",   text = "the folder still has contents" },
}

-- ------------------------------------------------------------------ lookup tables
local by_id, by_name, err_by_id = {}, {}, {}
for _, c in ipairs(M.calls) do
  by_id[c.id] = c
  by_name[c.name] = c
end
for _, e in ipairs(M.errors) do err_by_id[e.id] = e end

M.by_id, M.by_name = by_id, by_name
M.COUNT = #M.calls
M.COST = { [0] = "constant", [1] = "path", [2] = "block" }

-- The number for a call name, for compilers. Errors instead of returning nil: a script
-- that names a call the system does not have must fail at compile time, not at 3 a.m.
function M.id(name)
  local c = by_name[name]
  if not c then error("Spark has no call named '" .. tostring(name) .. "'", 2) end
  return c.id
end

function M.call(id)
  local c = by_id[id]
  if not c then error("no Spark call has id " .. tostring(id), 2) end
  return c
end

function M.error_name(id) local e = err_by_id[id] return e and e.name or ("ERROR_" .. tostring(id)) end
function M.error_text(id) local e = err_by_id[id] return e and e.text or "unknown Spark error" end
function M.is_ok(id) return id == 0 end

function M.describe(id)
  local c = M.call(id)
  return string.format("%s (id %d, %d args, %s, capability %s)", c.name, c.id, c.args, M.COST[c.cost], c.cap)
end

return M
