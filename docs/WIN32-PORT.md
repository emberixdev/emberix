# Win32 API forwarding: how the next build goes

The goal this serves, in the user's order: the logo, then the APIs, then Firefox. This document is
the plan for the API step and the record of what has landed in it. It is written against the tree
as `0.5.26-m5`; steps 1 to 4 are landed in `0.5.27-m5`, step 5 is not.

## Where the personality stands

`kernel/core/win32.c` is one table of bound imports plus one handler per bound name:

```c
static uint64_t __attribute__((ms_abi)) host_get_tick_count(void) { ... }
...
{ "kernel32.dll", "GetTickCount", MSABI_CAST(host_get_tick_count), "a monotonic count", 0 },
```

The fourth field is a one-line account of what the handler does, which is also what `dlls` and
`resolve` print, so the table is its own documentation. Adding a function is three lines: the
handler, its row, and a test that reaches it from a real program.

`docs/FIREFOX-GAP.md` measures the target: `firefox.exe` imports 2,203 functions from 20 DLLs,
520 of them Windows, and 66 of those 520 are bound today. 454 are missing.

## The rule this step has to keep

A handler is not done when it compiles. It is done when a PE program calls it through its import
table and the result is checked. The tree's own rule is that green by absence is the failure mode
to fear: a bound name that no program calls proves nothing.

So step one is not a handler at all.

## Step 1 (done): a test program that calls a Win32 function and reports

`tools/wintest/api.S` is that program: sixteen kernel32 imports called in order, each answer
checked inside the program, `ExitProcess(0)` only if every check passed and `ExitProcess(1)` on the
first failure. `tools/mkpexe2.py` turns it into `testapi.pe`, `tools/bin2c.py` embeds it, and
`tests/test_exe.c` runs it through `win32_run()` and asserts that it ran, that nothing was denied,
that all sixteen imports resolved and that it exited 0. test_exe is 97 checks with it.

The original plan for this step follows, because it is what the program is for.

### The plan it was built from

Build a small PE with `tools/mkpexe2.py` (the same path `testnotepad.pe` and `testglcube.pe`
take) whose code calls a list of kernel32 imports in order, checks each result, and writes one
line per call to `OutputDebugStringW` - pass or fail, with the name. `tests/test_exe.c` runs it the
way it runs the notepad program and asserts the log lines.

Why this first: every later handler gets a test for free by adding a call to that program, and a
handler that is bound but never reached shows up as a missing line in the log rather than as a
quiet gap.

## Step 2 (done for the memory and string group): about 16 functions, no new subsystem

Landed and reached by the test program above: `GetProcessHeap`, `HeapAlloc`, `HeapFree`,
`HeapSize`, `GlobalAlloc`, `GlobalFree`, `GlobalLock`, `GlobalUnlock`, `GlobalSize`, `LocalAlloc`,
`LocalFree`, `SetLastError`, `GetLastError`, `lstrlenW`, `GetACP`, `GetSystemDefaultLCID`,
`GetUserDefaultLCID`, `GetCurrentThreadId`, `GetCurrentProcessId`.

Two notes on how they are built. The host has no kernel heap, so `win32.c` carries a small shim
under `HOST_TEST` with the same contract as `kmalloc`/`kzalloc`/`kfree`/`ksize` (a size word in
front of each block), and the kernel build uses the heap itself. And the last-error word is cleared
by `win32_clear_last_error()`, so one program cannot inherit another's error.

The table it was planned from:

These need nothing the tree does not already have - `kmalloc`, `kzalloc`, `kfree` and `ksize`
exist in `kernel/mm/heap.h`:

| function | behind it |
| --- | --- |
| `GetProcessHeap` | a fixed pseudo-handle, the same one every call |
| `HeapAlloc`, `HeapFree`, `HeapSize` | `kmalloc` / `kfree` / `ksize`, with `HEAP_ZERO_MEMORY` honoured by `kzalloc` |
| `GlobalAlloc`, `GlobalFree`, `GlobalLock`, `GlobalUnlock`, `GlobalSize` | the same heap; a global is a heap block and its lock is itself |
| `LocalAlloc`, `LocalFree` | the same heap again, because they are the same thing on Win32 |
| `SetLastError`, `GetLastError` | one word per run, cleared when a run starts |
| `lstrlenW` | the length of a UTF-16 string, NULL is 0 |
| `GetACP`, `GetSystemDefaultLCID`, `GetUserDefaultLCID` | 1252 and 0x0409, stated rather than guessed |

The one design point worth writing down: a heap block has to know its size for `HeapSize` and
`GlobalSize`, and `ksize()` already answers that, so no header is added and no bookkeeping is
duplicated.

## Step 3 (done): files, five functions, one handle table

`CreateFileW`, `ReadFile`, `WriteFile`, `SetFilePointer` and `CloseHandle` are bound. A handle is a
slot number with a fixed high word; the slot holds the VFS node and the position; `CloseHandle`
gives it back; sixteen open files is the limit and the seventeenth call fails instead of reusing a
slot. `CREATE_ALWAYS` truncates, `CREATE_NEW` refuses an existing file, and a path directly in the
root has the root as its parent. A path outside ASCII is refused rather than mangled.

The API test program now does a round trip through it: create `/api.txt`, write two bytes,
`SetFilePointer` back to the start, read them back, compare, close. It caught two real bugs on the
way: the root-level path case above, and that a test bed with no `/Home` cannot create a file
under a directory that is not there.

The plan it was built from:

`CreateFileW`, `CreateFileA`, `ReadFile`, `WriteFile`, `SetFilePointer` need a handle table over
the VFS: a slot, a file index, a position, and a close that frees the slot. The VFS already has
`vfs_open`, `vfs_read`, `vfs_write` and a file size, so this is bookkeeping, not storage. The
notepad program writes its file through the personality today; these five make it a real handle.

## Step 4 (done): sync and identity, ten functions

Bound and reached by a real program: `InitializeCriticalSection`, `DeleteCriticalSection`,
`EnterCriticalSection`, `LeaveCriticalSection`, `InterlockedIncrement`, `InterlockedDecrement`,
`TlsAlloc`, `TlsSetValue`, `TlsGetValue`, `WaitForSingleObject`. `GetLastError` was already bound
and is what the wait's refusal is read through.

A critical section is a counter in the program's own structure, so a program that reads the count
after entering sees one, then two, then one, then zero - the truth about a single-threaded
personality rather than a fiction about locking. The interlocked pair are real atomics on the
program's memory. `TlsAlloc` hands out the next free index from a 64-slot table and returns
`0xFFFFFFFF` when there is none, `TlsSetValue` and `TlsGetValue` work on that table and set
`ERROR_INVALID_PARAMETER` for an index that was never allocated. `win32_sync_reset()` clears the
table at the start of a run, so one program cannot inherit another's slots.

`WaitForSingleObject` refuses: `WAIT_FAILED` with `ERROR_NOT_SUPPORTED`. With no scheduler behind
it, returning `WAIT_OBJECT_0` would tell a program a wait happened when it did not, and the first
program to trust that would run ahead of the state it thought it had waited for.

The test is its own program, `tools/wintest/api2.S`, because one import section holds 23 names and
the file test already uses 21 of the first program's slots: twelve imports, each answer checked
inside the program, and the exit code is the number of the check that failed, so a red run names
itself. `tests/test_exe.c` asserts it ran, that nothing was denied, that twelve imports resolved
and that it exited 0. test_exe is 102 checks with both programs.

One bug came out of it, and it was in the test rather than the kernel: the program stored
`TlsAlloc`'s index as 32 bits and read it back as 64, so the upper half of the register was
whatever had been on the stack and `TlsGetValue` was handed an index that was never allocated -
which the handler correctly refused. The check now reads the index as 32 bits. It is worth
recording because it is the shape of mistake this test bed exists to catch: the handler was right
and the program that called it was wrong, and only running the program could tell the two apart.

## Step 5 (started): ordered by what Firefox reaches first

The order is in `docs/WIN32-STEP5.md`, and it is driven by `firefox.exe`'s own startup rather than
by finishing a subsystem. Batch 1 is the kernel32 strings, paths and environment; the first three
of it are landed:

- `lstrlenA` - bytes before the NUL, NULL is 0.
- `MultiByteToWideChar` - 1252 or UTF-8 to UTF-16, a negative source length meaning NUL-terminated
  with the NUL counted, and a NULL destination asking for the length.
- `WideCharToMultiByte` - the way back, with `lpUsedDefaultChar` set when a character 1252 cannot
  hold becomes the default character.

The test is in `tools/wintest/api2.S`: the program calls `lstrlenA` on `"abc"`, converts it to
UTF-16 with a negative length, checks the three units and the NUL, converts it back and compares
the bytes with what it started with, then does the same with a two-byte UTF-8 pair (`C3 A9` to
one unit, and back to the same two bytes). Fifteen imports resolved, exit 0, test_exe 102 checks.
Nothing was counted until that program passed - the handlers existed for a while before the count
moved, which is the point of the rule.

Batch 1 finished with a second program, `tools/wintest/api3.S`, which checks the paths,
environment and version calls: `CompareStringA/W`, `GetCurrentDirectoryA`, `SetCurrentDirectoryA`,
`GetFullPathNameA`, `GetFileAttributesA`, `GetEnvironmentVariableA`,
`ExpandEnvironmentStringsA`, `GetTempPathA`, `GetWindowsDirectoryA`, `GetVersionExA` and
`GetVersion`. It found four real bugs, all in the new code: a `".."` at the root produced an empty
path, a relative name resolved to a doubled separator, `ExpandEnvironmentStringsA` returned the
length without the terminating null Windows counts, and the first version check hardcoded Windows
XP while the personality's default is another release. The version check is now a cross-check:
`GetVersion` and `GetVersionExA` have to agree, so changing the personality's version cannot make
the test lie. `GetModuleFileNameA` is deliberately still unbound: nothing has given a run a
program name yet.

Registry, COM, GDI objects and the window class table are still the long part. The measurement in
`docs/FIREFOX-GAP.md` stands: nothing shows a window until most of them exist together, and the
nine Firefox DLLs bring their own Windows imports on top of the 520.

## Where this stops being a plan

The step after step 5 is the one that matters: `firefox.exe` itself, 7.3 MiB at image base
0x10000000 with no relocations, loaded by the loader whose second-module path now works
(`docs/LOADER.md`). The first honest measurement after that is how far into its own startup it
gets before it asks for something that is not there.
