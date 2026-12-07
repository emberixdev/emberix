# The DLL layer: three tiers

The rule in one line: **a few core DLLs are written in Lua, a few common ones are ours in C,
and everything else is the real file, loaded as it is.**

## Tier 1: core, in Lua

The foundation every program stands on. Written as Lua tables that the loader binds imports
against:

| DLL | File | Why it is core |
| --- | --- | --- |
| kernel32.dll | `core/lua/dll/kernel32.lua` | every program imports it: files, memory, processes, strings |
| user32.dll | `core/lua/dll/user32.lua` | every program with a window imports it |

gdi32 is core and unbuilt: it is the foundation for anything that draws, not a wrapper and not a
convenience, so it joins the table above the day it exists. Until then this doc says it is core
rather than listing it somewhere it does not belong.

Adding to this table is a decision, not a step: a DLL belongs here only when programs we let
through import from it directly, and only when it is the floor rather than a convenience.

## Tier 2: common but not core, ours in C

The libraries many applications import that are not the foundation. These are real PE DLLs
built by us from our own `windows.h` headers and shipped with the system: msvcrt, comctl32,
shell32, ole32 and the like.

The reason they are C and not Lua: Microsoft churns these libraries constantly, so a
hand-maintained Lua translation would rot, while a C build against the Windows API stays
faithful and is cheap to bring forward. They are not a rewrite of Windows; they are our
implementation of a documented interface.

Proposed tier-2 list for review before anything is built:

| DLL | Why it is tier 2 |
| --- | --- |
| msvcrt.dll | the C runtime most real programs link against |
| comctl32.dll | controls: list views, tree views, progress bars, the common dialogs |
| shell32.dll | shell services: file operations, known folders, the recycle bin |
| ole32.dll | COM entry points, which most installers touch at startup |
| advapi32.dll | registry and service APIs; belongs to the registry job, not this one, because it is the face of the registry and security APIs and has nothing to stand on until the registry exists |

A user is free to replace any of ours with Microsoft's real DLL. That is their choice and it
has to work: nothing in the system may depend on ours being the copy that is loaded.

## Tier 3: everything else

The real file, loaded as it is. `kernel/core/dll.c` loads it, binds its imports against tier 1,
and runs its code. A wrapper DLL whose functions only forward to kernel32 or user32 needs no
translation at all: if it loads and binds, it works.

## The constraint this puts on tier 1

If Microsoft's real comctl32 can be dropped in, it imports from kernel32 exactly as Microsoft's
does. So tier 1 has to satisfy the real imports, not only the imports our own DLLs happen to
use. The test that proves the core is faithful is loading a genuine Microsoft DLL of a tier-2
library against our core and seeing it bind. When it does not bind, the missing import is the
bug: an API to add to tier 1, never a stub that returns success.

## How to audit the tree

    find core/lua/dll -name '*.lua'

The files there must match the tier-1 table exactly. A file for a tier-2 library is the wrong
shape: it belongs in C, or not at all.
