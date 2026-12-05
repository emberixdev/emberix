# Cinder apps: the `.cin` format and the machine that runs it

Updated: 0.5.16-m5, 5 December 2026, 05:00 Cairo.

There are two things called Cinder in this tree, and they are different layers. Keep them apart:

| | what it is | compiler | runtime |
|---|---|---|---|
| **Cinder, the language** | Lua 5.4, edited for system scripts: strict, Spark calls resolved at compile time, time and date literals. `docs/LANGUAGE.md`. | `tools/cinderc.py` (`.cinder` -> `.lua`) | the real Lua 5.4 VM |
| **Cinder apps** (this file) | a compiled program: a header, a constant pool and bytecode for a small stack machine inside the kernel. `.cin` | `tools/cinderbc.py` (`.cin` source -> `.cin` bytecode) | `kernel/cinder/vm.c` |

The second exists because an app that the desktop launches cannot depend on the Lua runtime being
up, cannot allocate, and must never be able to take the kernel with it. A `.cin` app has a fixed
stack, a fixed string arena, a fixed table pool, six builtins and an instruction budget, all inside
one `struct cinder`. There is no parser in the kernel: the code that turns text into instructions
cannot be reached from a running app at all.

The two are not yet bridged: a `.cin` app cannot call Spark yet, and a `.cinder` script cannot be
compiled to `.cin`. That bridge is the next layer, and nothing here pretends otherwise.

## Where an app comes from and where it runs

* The sources live in `core/cinder/apps/*.cin`. The build compiles them with `tools/cinderbc.py`,
  embeds the bytes with `tools/bin2c.py`, and the kernel places them in the tree at boot:
  `/Apps/demo.cin`, `/Apps/hello.cin`, `/Apps/many.cin`, `/Apps/edges.cin`.
* A `.cin` file in `/Apps` appears in the Start menu by itself: the menu builds its rows from the
  directory when it opens, so a program that is in the tree is a program on the desktop.
* Opening one (Start menu row, or the file manager) runs it in its own window
  (`kernel/gui/cinderapp.c`). The window shows what the app printed, a line at a time, scrolled to
  the end; the arrows and PageUp/PageDown walk back through the output; Enter or F5 runs it again.
* When the machine stops an app it prints the sentence it stopped with after the app's own output,
  on its own line, so the last line before the failure is still on the screen.

## The file format

All numbers are little-endian. Version 2 (version 1 had no local count in `CALL`; a version 1 file
is refused with "the file was built for another version of the Cinder machine; rebuild it").

```
"CIN1"           4 bytes, magic
version          1 byte, 2
constants        u16
locals           u16          slots the top level needs
code length      u16          bytes
constant pool    constants entries, in order:
                   0x00                      nil
                   0x01 + 8 bytes            a 64-bit signed integer
                   0x02 + 1 byte             true (1) or false (0)
                   0x03 + u16 + bytes        a UTF-8 string
code             code length bytes
```

## The instruction set

Stack machine, operands as shown. `K<n>` means "constant number n".

| opcode | operand | what it does |
|---|---|---|
| `NOP` | | nothing |
| `K` | u16 index | push a constant |
| `LOAD` | u16 slot | push a local (the slot is relative to the current frame) |
| `STORE` | u16 slot | pop into a local |
| `ADD` `SUB` `MUL` `DIV` `MOD` | | pop two, push the result. `ADD` concatenates when either side is a string |
| `NEG` `NOT` | | pop one, push the result |
| `LT` `LE` `EQ` `NE` | | pop two, push a boolean. `>` and `>=` are compiled as `LT`/`LE` with the operands swapped |
| `JMP` `JZ` `JNZ` | i16 offset | relative to the byte after the operand |
| `CALLK` | u8 builtin, u8 argc | call a builtin by number |
| `CALL` | u16 target, u8 argc, u8 locals | call code at an address, giving the frame that many slots |
| `RET` | | return the value on top of the stack to the caller |
| `GETK` `SETK` | u16 constant | `t.name` read / write |
| `GET` `SET` | | `t[k]` read / write: the stack holds the table, then the key, then (for `SET`) the value |
| `NEWT` | u8 count | make a table from that many values on the stack |
| `LEN` | | the number of fields of a table |
| `CONCAT` | u8 count | concatenate that many values into a new string |
| `HALT` | | the program is done |
| `DUP` `POP` | | the top of the stack, twice or not at all |

## What the compiler accepts

`tools/cinderbc.py` reads a Lua-shaped subset. A `.cin` source is a sequence of statements:

```
local name = expression          one name, one value
name = expression                assignment to a local
t[k] = expression                assignment into a table
t.name = expression              assignment into a field
if cond then ... elseif cond then ... else ... end
while cond do ... end
for i = start, stop [, step] do ... end        step must be a number written in the loop
function name(a, b) ... end      a global function, called by name, defined anywhere in the file
return [expression]
f(a, b)                          a call, as a statement
```

Expressions: integers (`42`), strings (`"text"`), `true`, `false`, `nil`, a name, `t[k]`, `t.name`,
a table constructor with positional values (`{1, 2, "three"}`), a call, unary `-` and `not`, and the
binary operators `* / % + - .. < <= > >= == ~= and or`. `--` starts a comment. `;` separates
statements. Anything else is a compile error with a line number.

## The differences from Lua 5.4, honestly

This is the list a person needs before writing a `.cin` app. It is not a subset with surprises: the
compiler refuses what it does not implement, and says which line.

| Lua 5.4 | Cinder `.cin` |
|---|---|
| floats and integers | integers only: 64-bit, wrapping. `7 / 2` is `3`, `%` follows C, `x / 0` stops the app with "the app divided by zero" |
| `#t` | `len(t)` counts a table's fields; there is no `#` operator and no string length operator |
| `break`, `goto`, `repeat` | none of them. A loop ends on its condition or by `return` |
| multiple returns, multiple assignment, varargs | one value per call and per assignment |
| closures, anonymous `function(x) ... end`, upvalues | named functions only, defined at the top level, no upvalues |
| `local function f()` | `function f()` (a global name the compiler resolves to an address) |
| metatables, `__index`, `__add` | none |
| the string library, `s:upper()`, method syntax | none: no `:` at all, and only `..`, `==`, `~=` work on strings |
| `table.insert`, `pairs`, `ipairs`, `next` | none. A table has fields, `len` counts them, and there is no iteration over one |
| `pcall`, `error` | none. A failure stops the app with a sentence |
| a computed `for` step | the step has to be a number written in the loop, because the direction decides the exit test and a loop that silently runs the wrong way is the worst bug a compiler can hand you |
| any number of locals | 60 per function, `CI_STACK` (256) values in total |
| strings that grow with the work | a 4 KiB arena and 64 string objects, with a collector that reclaims what the app can no longer reach (see below) |

## Limits, and what happens when they are reached

| limit | value | when it is reached |
|---|---|---|
| values on the stack | 256 | "the app used more stack than it has" |
| call depth | 16 | "the app called itself too deep" |
| string objects / string bytes | 64 / 4096 | the collector runs first; if it cannot help: "the app used more string space than it has" |
| tables / fields per table | 32 / 16 | "the app used more tables than it has" |
| constants | 256 | a compile error, not a runtime one |
| code | 16384 bytes | a compile error |
| instructions | 2,000,000 per run | "the app ran too long and was stopped (instruction budget)" |

Every one of those is a sentence in the app's window, after the output that led to it. Nothing
crashes, nothing is silently truncated, and the desktop is still there afterwards.

## The string collector

A fixed pool plus a loop that builds strings is a wall: the demo builds twenty-odd strings per run
and any longer loop would hit it. So when an allocation cannot be served, the machine marks every
string the app can still reach - the stack, the constant pool, and the fields of every table - frees
the rest, and packs the live bytes down into one free run. Values name strings by index, so a sweep
never moves a value; only each string's offset into the arena changes. `tests/test_cinder.c` makes
500 allocations out of a 64-string pool and checks that a string the app still holds is intact
afterwards.

## The builtins

Registered in this order, and numbered the same way in the compiler; the two lists are kept in step
by the test that runs an app using all six.

| number | name | what it does |
|---|---|---|
| 0 | `say(x)` | print a value and a newline |
| 1 | `abs(x)` | the absolute value |
| 2 | `min(a, b)` | the smaller |
| 3 | `max(a, b)` | the larger |
| 4 | `len(t)` | the number of fields of a table, or the length of a string |
| 5 | `str(x)` | a value as a string, printed by the same printer `say` uses, so the two always agree |

`str` and `say` print `nil`, `true`, `false`, `table` and integers the same way. There is no
formatting language.

## Working on it

```sh
python3 tools/cinderbc.py core/cinder/apps/demo.cin build/cinder/demo.cin   # compile
python3 tools/cinderdis.py build/cinder/demo.cin                            # disassemble
make -s build/tests/test_cinder && ./build/tests/test_cinder                # the machine's tests
./build/tests/mkshot ember /tmp/shot.ppm cinder                             # render the desktop
```

`tools/cinderdis.py` is the debugger of record for a wrong answer: it prints the constant pool and
one line per instruction with constant names, jump targets and call targets resolved. Two real bugs
in the compiler were found that way (a table `SET` reading the key as the table, and a descending
`for` exiting on the wrong test).

## What is not there yet

* No input to a running app: the window shows output and re-runs, but a `.cin` app cannot read a
  key or a click yet.
* No Spark calls, so no windows, no drawing, no files, no time from inside a `.cin` app.
* One machine, so one app runs at a time (each window keeps its own captured output).
* 40 lines of captured output per window; past that the app's own text says more output was cut.
* No floating point, no strings that grow, no modules: a `.cin` app is one file.
