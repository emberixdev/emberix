# Shapes and route tables (current state)

A Shape is a Lua-syntax file: `shape = { name, version = 1, backslash = true|false }` and `rules = { ... }`.
Rule fields: `match`, `action` ("deny" | "route" | "synthesize"), `to`, `layered`.

- `match` may end in `\*` or `/*` (that folder and everything under it) or be exact. `*` anywhere else is an error.
  `%user%`-style variables are filled when the Shape is compiled for a Cup (`--var user=Sam`).
- Most specific rule wins (deepest prefix; exact beats prefix). No match means deny. Same pattern twice: deny beats
  synthesize beats route.
- `route` needs `to` (an absolute Emberix path under /Core /Apps /Shapes /Home /Drives /Settings /Temp, optionally ending
  in `/*` to carry the rest of the path over). `layered = true` marks changes that go through the undo journal.
- `synthesize` takes an optional provider name in `to`.
- Policy floor, enforced in the kernel whatever the Shape says: writes that resolve to /Core are PROHIBITED; `..` is
  resolved before matching so it cannot dodge a deny.
- Matching ignores ASCII case; output keeps the case the app used.

Compile: `python3 tools/shapec.py shapes/windows-classic.lua out.flxt --var user=Sam`. The binary (FLXT) is a hash table
the kernel validates field by field before use (`route_table_load`), see `kernel/route/route.h`. Lookup cost is one
hash step per path level.

Honest status: `tools/shapec.py` reads the declarative Lua subset above. The embedded Lua 5.4 Shape Manager
(Milestone 7) is not built; it must emit the same bytes. Cups, capability handles and syscalls (Milestones 4 and 6)
do not exist yet, so the engine runs inside the kernel demo only.
