# The Win32 personality and a windowed .exe

What happens today when a PE executable is handed to this system, how far it gets, and where
the line is. The short version: it loads and its imports resolve, and on the host its own code
runs and opens real Hearth windows; in the kernel it does not run yet, and the log says so
instead of pretending.

## The image

`tools/mkpeexe.py` writes it, because there is no Windows toolchain here and the point is to
have a real program, not a description of one. It is a genuine AMD64 PE32+ executable:

* machine 0x8664, subsystem 2 (WINDOWS_GUI), one section of code and one of read-only data;
* an entry point that calls, in order, `user32!MessageBoxW(NULL, L"Hello from a real PE .exe",
  L"test.exe", MB_OK)`, `user32!CreateWindowExW(0, L"EmberixTestWindow", L"Emberix Test",
  WS_OVERLAPPEDWINDOW, 40, 40, 420, 220, ...)` and `kernel32!ExitProcess(0)`;
* a real import directory: two DLL descriptors, two import name tables, two IATs, hint/name
  entries, and the three wide strings in its own `.rdata`;
* position independence: every string is reached with a RIP-relative `lea` and every import
  through the IAT, so the loader may map it wherever it likes without relocating it. It still
  declares an image base, because a PE has one.

It ships in the image at `/Programs/test.exe` (2048 bytes) and the shell has `exe [path]`.

## The kernel's path: `win32_load`

`kernel/core/win32.c` parses the image with `pe.c`, makes a fresh address space, and maps it
with `pe_load`, which is the same loader the DLL tests use: pages mapped with the section's
access, base relocations applied, and one generated thunk per imported function (route to a
Spark call, synthesize a personality answer, or deny with the reason). The result is reported
by the `exe` command: where it was mapped, where its entry point is, how many imports resolved,
how many the personality refuses, how many relocations it needed.

Then it is unmapped again, and the command says why:

> not run: its imports end in a syscall and a program needs the ring-3 gate

That is the honest state. The thunks are `syscall` stubs written for a program running in ring
3, and there is no gate that takes a program's imports from ring 3 into the personality yet.
Running the image in ring 0 to "make it work" would be a lie about what the system does: it
would run with the kernel's privileges and the syscall stubs would take a fault.

What is missing for the rest, in order:

1. a syscall entry for the thunks (the CPU side exists: the kernel already has SYSCALL/SYSRET
   state and a ring-3 switch for Cups);
2. passing the Win64 argument registers through to the synthesize providers, so
   `MessageBoxW` can see its text and `CreateWindowExW` its title;
3. a message loop: `GetMessageW` is still denied by `core/lua/dll/user32.lua` ("there is no
   message loop yet"), and a window that cannot be pumped is a window that cannot be closed.

## The test bed's path: `win32_run`

Host builds only (`tests/test_exe.c`). The image is parsed by the same `pe.c`, laid out in
executable memory at its section RVAs, its IAT is filled with stubs that call the personality,
and then its entry point is called: the program's own machine code, not a simulation of it.

The personality behind those imports is the Hearth window manager:

* `user32!MessageBoxW` opens a dialog whose title is the program's caption and whose body is
  the program's text, and answers IDOK;
* `user32!CreateWindowExW` opens a window titled what the program asked for and answers with
  its handle;
* `kernel32!ExitProcess` records the exit code and ends the run.

`tests/test_exe.c` checks the image (subsystem, entry point, import directory), the run (three
imports resolved, none denied, exit code 0, two windows), the windows themselves (the dialog
titled `test.exe` carrying "Hello from a real PE .exe", the window titled `Emberix Test`), and
that the desktop draws them.

One thing this cost, and it is worth writing down: the stubs must be declared `ms_abi`. The
program calls with the Win64 convention (`rcx, rdx, r8, r9`), and a plain C function reads
`rdi, rsi, rdx, rcx` on this host, so every argument arrives one register off. It showed up as a
dialog titled with the message body and an exit code of 95232576, which is a register's worth of
the image, not a mystery.

## What this is not

Not a Windows compatibility layer. Three functions are bound, the window they create is a
Hearth window with no message queue behind it, and nothing about GDI, the registry, threads or
the loader's search order is implemented. It is the first honest step: a real .exe, its real
code, its real imports, and a window with text on the screen.

## 0.5.7-m5: six more calls bound

The test bed binds imports to host functions that stand in for them, declared `ms_abi` because
a Win64 program passes its arguments in rcx, rdx, r8 and r9. As of 0.5.7-m5 it binds nine:

| call | what it does here |
| --- | --- |
| `user32!MessageBoxW` | opens a Hearth dialog with the program's own caption and text |
| `user32!MessageBoxA` | the same, reading ANSI strings out of the program's image |
| `user32!CreateWindowExW` | opens a Hearth window titled as the program asked |
| `kernel32!ExitProcess` | ends the run, records the exit code |
| `kernel32!GetCommandLineW` | a wide `C:\test.exe` the program can read |
| `kernel32!GetTickCount` | a monotonic millisecond count (there is no scheduler underneath, so it advances a frame per call and never runs backwards) |
| `kernel32!Sleep` | returns at once and says so: there is nothing to yield to yet |
| `kernel32!GetModuleHandleW` | the loaded image's base, for NULL and for the program's own name |
| `kernel32!OutputDebugStringW` | the program's log line, into the kernel's log as `[exe] ...` |

An import that is not in that table is still refused by name, and the refusal is what the
desktop's error dialog shows (`app.exe: kernel32.dll, error 126`).

What is still missing, and what the next milestone is: the program runs on the test bed's
host, not in ring 3. The Cup (the ring-3 container with its own page tables, user-memory
checks and Spark syscalls) exists and runs ELF programs; a PE loader for the Cup, a stub page
of `syscall` thunks for its imports, and a `GetMessageW` loop that hands it window messages are
the pieces that turn "loads and describes a .exe" into "runs a .exe".

## 0.5.11-m5: the .exe runs in ring 3

Until this build the kernel path stopped short. `win32_load()` parsed an image, mapped it into a
fresh address space, filled its import table with the loader's thunks - each one a `syscall` with
a Spark call number - and then unmapped it, because nothing entered ring 3 with a PE image and
the thunks had no gate to reach. The `exe` command said so in those words.

Now it goes all the way:

- `cup_load_pe()` (`kernel/core/cup.c`) parses the image, maps it into the Cup's own page tables
  at `USER_BASE` with its pages user accessible, applies its relocations, fills its imports with
  the thunks, registers the image span as a user range so `copy_from_user` checks cover it, and
  maps the same one-page stack the ELF path maps. A Cup does not care which kind of program it
  is running; only the loader differs.
- `win32_run_in_cup()` (`kernel/core/bringup.c`) builds a Cup with the Windows route table and
  the Win32 API map, loads the image, and enters ring 3 on its entry point. It blocks the caller
  until the program leaves through `ExitProcess` or faults; a fault is `cup_kill`'s, which prints
  what happened and leaves the kernel running with one Cup fewer instead of taking the machine
  down.
- The shell's `exe <file>` command now runs what it used to only describe. The Cup's exit code
  comes back to the shell line.

What is honest about it: this is host-tested only as far as the loader and the thunks go
(`test_peload`, `fuzz_peload`, `test_exe` run the image's own machine code against the host
testbed's bindings). The ring-3 entry with a PE image has not been booted by me; there is no QEMU
in the build sandbox. The first boot that runs `exe /System/apps/app.exe` is the real test, and
if it fails it will name itself: `cup_kill` prints the vector, the error code and the faulting
instruction pointer, and the `exe` line prints the loader's reason when the image never gets that
far.

Limits that remain, stated rather than hidden: one Cup at a time, so the desktop is frozen while
the program runs; no per-program heap beyond its image and one stack page; a windowed program
gets a window from the personality but no message loop of its own yet (`GetMessageW` returns
nothing to pump), so a program that waits for input finishes immediately.

## 0.5.12-m5: the .exe does not freeze the desktop

`win32_start_in_cup()` starts the program on the Cup's own thread and returns, so the desktop
keeps drawing, the clock keeps ticking and the mouse keeps moving while a .exe runs. `cup_start()`
is `cup_run()` without the wait; the blocking form is still there for a caller that wants it.
`win32_exe_finished()` reports the end once: the exit code, or "it faulted" for the path that
went through `cup_kill`. The shell asks for it on the next line typed, so `exe /Apps/test.exe`
now prints that it is running, the desktop stays live, and the next command shows how it ended.
One Cup at a time still: a second `exe` while the first is running is refused with a reason
rather than clobbering the first program's address space.

## The message loop: the plan, written down before the code

A Windows program does not run and exit; it runs, then waits in `GetMessageW` until the window
manager hands it something, and leaves when it gets `WM_QUIT`. That wait is the piece this system
does not have yet, and `user32.lua` says so in its own words: `GetMessageW` and `CreateWindowExW`
are denied with "there is no window server yet". Making it real needs five things, in this order:

1. **A queue per Cup.** `struct cup` gets a small ring of `{ msg, wparam, lparam }` (eight is
   enough for a first cut), plus `cup_post()` to append one and `cup_wait_msg()` to take one.
   `cup_wait_msg()` blocks the calling thread on an empty queue and is woken by `cup_post()`:
   the same `sched_block`/`sched_wake` pair `cup_run()` already uses, which is why the Cup's
   thread pointer is the only handle needed.
2. **Three Spark calls.** `message-wait` (blocking take, writes the MSG struct into the Cup's own
   memory through `cup_copy_out`, returns 0 for `WM_QUIT` and non-zero for anything else),
   `message-post-quit`, and `message-post` so a program can post to itself. They belong in
   `core/lua/ember/spark.lua` with the cup capability, so `tools/sparkgen.py` regenerates the
   table and the numbers stay consistent.
3. **The DLL entries.** In `core/lua/dll/user32.lua`, `GetMessageW` and `PostQuitMessage` move
   from `deny` to `route` at those Spark calls, and `TranslateMessage` / `DispatchMessageW` become
   `synthesize` no-ops returning zero. That is honest: there is no WNDPROC dispatch yet, so a
   program that relies on `DispatchMessageW` calling its own window procedure still does its own
   work. `CreateWindowExW` can route to a personality call that opens a Hearth window owned by the
   Cup (`wm_open(..., owner = cup->id)`), which is what `struct wm_window.owner` was for.
4. **The window manager posts.** A click or a key in a window whose `owner` is a Cup becomes
   `WM_LBUTTONDOWN` / `WM_CHAR` in that Cup's queue. `wm.c` gets one hook
   (`wm_set_message_hook(owner, msg, wparam, lparam)`) so the window manager keeps no knowledge of
   Cups; `desktop.c` wires the hook to `cup_post_by_owner()`.
5. **A test that fails when the wire is missing.** The queue and the blocking take are pure logic
   and belong in a host test (post three, take three, block on empty, wake on post, `WM_QUIT`
   returns 0). The window-manager end is the same shape as `test_e2e`: a click in a Cup-owned
   window has to leave a `WM_LBUTTONDOWN` in that Cup's queue, or the loop is a stub with a
   comment on it.

Until that lands, a .exe that waits for input gets a denial from `GetMessageW` and finishes, which
is the honest behaviour and is what the exit line will show.

## 0.5.14-m5: the queue, the wake, and the click that becomes a message

The first three pieces of the message loop are in, and the wire that matters most is tested:

- `kernel/core/msgq.c` is the ring itself: eight messages, first in first out, a full queue
  refuses the ninth instead of growing, and every function is NULL-safe. `tests/test_msgq.c`
  covers order, wrap-around across the seam, a full queue, and peeking without taking.
- `struct cup` carries one `struct msgq msgs` and a `waiting_msg` flag. `cup_post()` pushes a
  message and wakes the Cup's thread when it is blocked; `cup_wait_msg()` takes one, and blocks
  on an empty queue until there is one or the Cup is going away. Both use the `sched_block` /
  `sched_wake` pair the Cup's thread already lives on. `cup_by_id()` is how the window manager's
  owner id becomes a Cup: one Cup runs at a time, so it is a comparison, not a search.
- `wm_set_message_hook()`: a left click inside a window whose `owner` is not zero leaves
  `WM_LBUTTONDOWN` in that owner's queue, with the click in the window's content coordinates in
  the low and high halves of lparam. The window manager keeps no knowledge of what an owner is;
  `desktop.c` turns the id into a Cup with `cup_by_id()` and posts.
- `tests/test_e2e.c` checks the whole wire with real mouse packets: a click in a window owned by
  Cup 7 puts exactly one `WM_LBUTTONDOWN` in that queue with the right coordinates, and a click
  in a window the kernel owns posts nothing at all.

Still to do for a program to see any of it: three Spark calls (`message-wait` blocking on
`cup_wait_msg`, `message-post-quit`, `message-post`) in `core/lua/ember/spark.lua`, and the
`user32.lua` entries that route `GetMessageW` and `PostQuitMessage` to them and synthesize
`TranslateMessage` / `DispatchMessageW` as no-ops. Keys are not posted yet either: the click path
is the one that is wired and tested. `CreateWindowExW` still denies, so a program cannot yet ask
for the window it would get clicks in; that is the next entry in this list, and the plan above
says the order.
