# API maps: where a foreign call goes

A Shape says what a Cup sees of the **filesystem**. An API map says what it sees of the
**system calls**. Both use the manifesto's three answers, and both are plain Lua files that
declare data and nothing else.

```
{ name = "CreateFileW",    action = "route",      spark = "file.open" }
{ name = "GetTickCount64", action = "synthesize", provider = "cup-clock" }
{ name = "OpenProcess",    action = "deny",       reason = "cups cannot open each other" }
```

* **route** turns the foreign call into exactly one Spark call, chosen when the map is
  compiled, so the app's `CreateFileW` becomes Spark 15 with no name lookup at run time.
* **synthesize** answers inside the Cup from a named stand-in provider. `GetTickCount64`
  becomes `cup-clock`: a clock that starts when the app does, which is what the app means.
* **deny** returns `PROHIBITED` and a written reason. `OpenProcess` is denied because a Cup
  cannot reach into another Cup.

A call that is not in the map is **denied**. An unknown import is not a licence to guess,
and a map is default-deny for the same reason a route table is.

## The two maps in this tree

| file | api | calls | route | synthesize | deny |
|---|---|---|---|---|---|
| `core/lua/maps/win32.lua` | win32 | 34 | 26 | 4 | 4 |
| `core/lua/maps/posix.lua` | posix | 32 | 25 | 3 | 4 |

Installed, they live at `/Shapes/Api/win32.lua` and `/Shapes/Api/posix.lua`, next to the
Shape that needs them: the Windows Classic Shape and the Win32 map together are the whole
cup. Names match case-insensitively (`CreateFileW` and `createfilew` are one entry), ASCII
only, the same fold rule the path normaliser uses.

## The file format

```lua
map = {
  name = "Win32",         -- up to 23 plain bytes, shown in the boot log
  version = 1,            -- the only version this compiler knows
  api = "win32",          -- up to 15 bytes, matched against the binary's imports
  calls = { { name = ..., action = ..., spark = ... }, ... },
}
```

Only `map` may be defined, and only these fields may appear. Every `spark` name is checked
against `core/lua/ember/spark.lua` at compile time; a typo fails the build, not the app.
The Lua loader (`core/lua/ember/apimap.lua`) runs a map file in the locked environment from
`ember.strict`, where `map` is the only name it may create. A map cannot call, read or
leave anything behind.

## Compiled form, "FLXM"

`tools/apimapc.py` compiles a map into one flat binary the kernel can trust:

```
header 64 B | open-addressing table of 20-byte entries | NUL-terminated string pool
```

Header: magic `FLXM`, version, flags, total size, FNV-1a checksum, call count, slots
(a power of two, at least 2x the count), table offset, string offset and length, api offset,
map name. Entry: hash of the folded name, name offset and length, action, Spark id, detail
offset and length, flags.

`kernel/route/apimap.c` validates every field before the map is used: magic, version,
size, checksum, limits, layout, per-entry action, string bounds and NUL termination, the
stored hash against the folded name, the probe chain (so every lookup terminates), duplicate
names, and — for a route — that the Spark id exists *and* that the detail string is that
call's name. A hand-edited map is refused; the boot log prints which check caught it.

A lookup is one folded-name hash and one probe, no allocation and no locks, so the millionth
call costs what the first one did. `tests/test_apimap.c` loads both shipped maps, resolves
route, synthesize and deny entries, checks case folding, and feeds the loader corrupted,
truncated, resealed and mis-sized tables.

## What is real today, and what is not

* **Real:** the maps, both compilers, the kernel loader and resolver, the Lua resolver, and
  the boot-time demo that resolves `CreateFileW`, `RegSetValueExW`, `GetTickCount64` and
  `OpenProcess` and prints the answer.
* **Not built yet:** the trap that *receives* a real Windows or POSIX call and dispatches it
  through this table. That arrives with userspace and the Cup (Milestones 4 and 6). Until
  then the maps are the table and the resolver, not a live ABI shim, and no Windows binary
  runs on Emberix yet.
