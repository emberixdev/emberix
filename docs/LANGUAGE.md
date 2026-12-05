# Cinder, the Emberix scripting language

Cinder is the language system scripts are written in. It is **Lua 5.4, edited** for this
system: the same syntax, the same VM, a smaller and stricter set of things a script can say.
The kernel stays C. Cinder is for everything around the kernel: system scripts, the scripts
that describe a Shape's behaviour, the small tools that ship in `/Core/Scripts`.

## The name

The family is the flame. **Ember** is the mascot, **Spark** is the interface every Shape
routes to, and **Cinder** is what is left when the fire has done its work: the small, hard,
finished thing that no longer burns. That is exactly the role the language plays. A Cinder
script is compiled once, at launch, and after that it is a number in a table. Nothing in it
runs while the system works, which is the manifesto's speed rule, and the name says so.

## Why a dialect and not a new language

The manifesto asks for a tiny fast kernel, and the master prompt asks for Lua 5.4 to be
embedded but never on the hot path. Two facts follow:

1. **One VM, not two.** A brand-new syntax would need its own parser, its own bytecode, its
   own garbage collector and its own bugs, and would sit next to the Lua VM we already
   embed. Cinder compiles to Lua 5.4, so the system runs exactly one engine and every
   Cinder script is also a readable Lua script.
2. **Strictness where it pays.** Plain Lua is forgiving: a typo becomes a global, `os` and
   `io` reach the real machine, and a missing `local` quietly allocates. A system script
   should fail loudly at compile time instead.

So Cinder removes things and adds three conveniences. Nothing else changes.

## The rules

A Cinder file starts with the line `--!cinder 1`. After that:

| rule | what it means | why |
|---|---|---|
| no implicit globals | every assigned name must be declared with `local`; `function f()` must be `local function f` | a typo is a compile error, not a `nil` at 3 a.m. |
| no `os`, `io`, `debug`, `load`, `loadfile`, `dofile`, `require`, `package`, `collectgarbage`, `_G`, `raw*`, `getfenv`, `setfenv` | the script cannot reach the machine or the interpreter | the system is reached through Spark, and a Cup holds only what it was given |
| `say(...)` instead of `print` | output goes to the Cup's console | one door to the outside, not a stdio table |
| `250ms`, `90d`, `1h`, `5min`, `800us`, `7w` | an integer count of nanoseconds, written as a unit | Ember Time has one exact counter; a unit literal cannot be misread |
| `t"2026-12-05T00:00:00Z"` | an exact Ember Time value, validated at compile time | a date that does not exist fails the build, not the app |
| `spark.file.open(...)` | resolved to `__spark(15, ...)` at compile time | no name lookup while the script runs |
| `time`, `unix`, `path`, `say`, `__spark`, `__date` | provided by the runtime | the shared core Lua files, not a module search path |

Everything else is Lua: tables, closures, `for`, `while`, string methods, integer division
with `//`, `pcall`. A Cinder script reads like Lua because it is Lua.

## What the compiler does

`tools/cinderc.py` is a token-level rewriter. It tokenises the file properly (strings,
long brackets, comments and numbers included, so a `spark.file.open` inside a comment or a
string is left alone), checks the rules, and then rewrites exact spans:

```
local sec, nsec = spark.time.now()      ->  local sec, nsec = __spark(35)
say("up for " .. (up // 1s) .. " s")    ->  say("up for " .. (up // (1 * 1000000000)) .. " s")
local d = t"2026-12-05T00:00:00Z"       ->  local d = __date(2026, 12, 5, 0, 0, 0, 0, 0)
```

The output keeps the original text, comments and layout, and carries a three-line header
saying what was compiled. Same input, same output, byte for byte.

## What it does not do

Stage 1 is deliberately small, and this is the honest list:

* **No syntax tree.** The compiler rewrites tokens, so it does not understand scope. The
  declaration check is file-wide: a name must be declared somewhere before its first
  assignment. It will not catch a variable used outside the block that declared it; the
  strict environment does that at run time.
* **No optimiser and no type checker.** Speed comes from the design (nothing on the hot
  path, names resolved at compile time), not from clever code generation.
* **Not yet running inside the system.** There is no embedded Lua in the kernel: the Shape
  Manager arrives at Milestone 7. Today `cinderc` and the core Lua files run on the host,
  and their tests run on a real Lua 5.4.

## Example

`core/lua/scripts/clock.cinder`:

```lua
--!cinder 1
local sec, nsec = spark.time.now()
local now = time.make(sec, nsec)
local up = spark.time.mono()

say("now        " .. now:format(120))
say("in 90 days " .. now:add_days(90):format(120))
say("up for     " .. (up // 1s) .. " s")
say("scripted   " .. t"2026-12-05T00:00:00Z":format(0))
```

compiled by `make lua-test` into `build/cinder/clock.lua`, which prints, in Cairo time:

```
now        2026-12-05 02:00:00 +02:00
in 90 days 2027-03-05 02:00:00 +02:00
up for     5 s
scripted   2026-12-05 00:00:00 UTC
```

## How the manifesto shapes it

| manifesto line | what Cinder does about it |
|---|---|
| "Scripts run when an app launches, never while it works" | the compiler runs at launch; a Spark call is a number afterwards |
| "Speed is a feature, not an afterthought" | names resolved to numbers at compile time, unit literals folded to integers, no interpreter in any hot path |
| "The kernel holds the floor" | a script cannot reach the kernel except through Spark, and cannot override a Shape |
| "An app only sees its cup" | no `os`, `io`, `require`; the modules a script gets are the ones the Cup was given |
| "Honest. Where something is unfinished, say so plainly" | this page, and the compiler's error messages, which name the line and the fix |
