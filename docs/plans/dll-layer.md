# The DLL layer: what is Lua and what stays a real PE

The rule, in one line: **only the core DLLs are written in Lua. Everything else stays a real
PE and goes through the loader.**

## The core set

These are the DLLs the shell and the programs we ship import from directly. They are the Lua
layer, and the list is fixed rather than grown by convenience:

| DLL | File | Why it is core |
| --- | --- | --- |
| kernel32.dll | `core/lua/dll/kernel32.lua` | every program imports it: files, memory, processes, strings |
| user32.dll | `core/lua/dll/user32.lua` | every program with a window imports it |

Adding to this table is a decision, not a step: a DLL belongs here only when programs we let
through import from it directly.

## Everything else

A DLL that is not in the table is a real PE file. `kernel/core/dll.c` loads it, binds its
imports against the core set above, and runs its code. A wrapper DLL whose functions only
forward to kernel32 or user32 needs no Lua at all: if it loads and binds, it works, and writing
a Lua translation of it is the wrong shape.

## The consequence, which is the part that has teeth

A wrapper only works if every import it asks for resolves. So the core set has to genuinely
cover the imports of everything we let through. When an import is missing, that is a missing
API on the list, not a stub that returns success - the same rule as everywhere else in this
tree: a call that reports success and does nothing is banned.

## How to audit the tree

    find core/lua/dll -name '*.lua'

Two files, both in the table above, is the correct answer. A third file there means someone has
started translating a wrapper, and it should be replaced by the real DLL through the loader.
