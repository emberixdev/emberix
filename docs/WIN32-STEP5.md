# Step 5: what Firefox asks for first

Written against `0.5.27-m5`. Steps 1 to 4 are in that build (51 of the 520 Windows imports
`firefox.exe` needs, measured in `docs/FIREFOX-GAP.md`). This document is the order for the
remaining 469, and the record of what has landed as it lands.

## The measure this step uses

Not "is this subsystem complete". The question for every batch is: **how many of Firefox's own
imports stop being missing, and does a real program reach them.** A batch that completes a
subsystem Firefox reaches late is worth less than one that unblocks its first ten minutes.

The target is `firefox.exe` 2.0.0.20: 2,203 imports from 20 DLLs, 520 of them Windows, and the
nine Firefox DLLs (`xul`, `mozjs`, `nss3`, `smime3`, `ssl3`, `nspr4`, `plc4`, `plds4`,
`xpcom_compat`) import more on top.

## The order, and why it is that order

| # | batch | names | why here |
| --- | --- | --- | --- |
| 1 | kernel32 strings, paths, environment | 16 | Every MSVCRT and XPCOM string path needs the A/W conversions; nothing else can be tested properly until they exist |
| 2 | kernel32 time and locale | 12 | The CRT's startup and every log line and date in the UI go through these; pure functions of their arguments |
| 3 | advapi32 registry | 14 | The profile, MIME types and plugin list are read before any window appears, and this is the smallest whole DLL on the list |
| 4 | user32 window class table | ~20 | The first window cannot exist without it; this is where a program starts to look like a program |
| 5 | gdi32 objects | 87 | Painting, once there is a window to paint |
| 6 | ole32 / OLEAUT32 | 40 | XPCOM registers components through COM; it is reached after the window and before the browser |
| 7 | the rest (msvcrt 114, the long tail) | ~280 | In whatever order the first real `firefox.exe` run asks for them |

Two deliberate omissions from the front of the list. **Threads** (`CreateThread`,
`WaitForMultipleObjects` on real objects) stay refused until there is a scheduler to back them,
for the reason `WaitForSingleObject` is refused today: telling a program a wait happened when it
did not is worse than telling it the truth. **Sockets** are not imported by `firefox.exe` directly
and are not on this list at all.

## Batch 1: strings, paths, environment

Sixteen names, none of which needs a new subsystem. Behind them: the heap that step 2 bound, the
VFS that step 3 bound, and one small per-run state block for the current directory, the module
path and the command line.

| function | behind it |
| --- | --- |
| `MultiByteToWideChar` | code page 1252 and UTF-8 to UTF-16, `MB_ERR_INVALID_CHARS` honoured, NULL buffer returns the length |
| `WideCharToMultiByte` | the same the other way, with the `lpUsedDefaultChar` flag set when a character cannot be represented |
| `lstrlenA` | bytes before the NUL, NULL is 0 |
| `CompareStringA`, `CompareStringW` | the `CSTR_LESS_THAN` / `EQUAL` / `GREATER_THAN` values for a case-sensitive ordinal compare, `LOCALE_USE_CP_ACP` accepted |
| `GetModuleFileNameA` | the program's own path, truncated rather than overrun, length in the return |
| `GetCurrentDirectoryA`, `SetCurrentDirectoryA` | one string per run, checked against the VFS before it is accepted |
| `GetFullPathNameA` | the current directory joined to a relative path, with `.` and `..` resolved |
| `GetFileAttributesA` | the VFS's own answer: directory, read-only, or `INVALID_FILE_ATTRIBUTES` |
| `GetEnvironmentVariableA`, `ExpandEnvironmentStringsA` | a small fixed environment: `TEMP`, `TMP`, `windir`, `SystemRoot`, `PATH`, and `%name%` substitution |
| `GetTempPathA`, `GetWindowsDirectoryA` | `/Temp` and `/Windows` in the VFS, trailing backslash included |
| `GetCommandLineA` | the program's own command line, quoted the way a CRT expects |
| `GetVersionExA` | the version the personality already reports, filled into the caller's structure |

The rule for each one is the rule for the whole step: bound means a PE program called it through
its import table and the answer was checked inside that program. A handler with no caller is not
counted, and the count in `docs/FIREFOX-GAP.md` does not move until the program passes.

## Status

- Batch 1: **done**, fifteen of its sixteen names landed and reached by real programs.
  `tools/wintest/api2.S` checks `lstrlenA`, `MultiByteToWideChar` and `WideCharToMultiByte`
  (ASCII round trip and a two-byte UTF-8 pair in both directions). `tools/wintest/api3.S` checks
  `CompareStringA`, `CompareStringW`, `GetCurrentDirectoryA`, `SetCurrentDirectoryA`,
  `GetFullPathNameA`, `GetFileAttributesA`, `GetEnvironmentVariableA`,
  `ExpandEnvironmentStringsA`, `GetTempPathA`, `GetWindowsDirectoryA`, `GetVersionExA` and
  `GetVersion`, which cross-checks the version structure against the packed call: one table, two
  ways of asking.
  The sixteenth, `GetModuleFileNameA`, is **not** done and is not counted: nothing has given this
  run a program name, and inventing one is the fiction this step exists to avoid. It waits for the
  loader to pass a name into `win32_run()`.
  Not claimed: three-byte UTF-8 and invalid sequences (written, no program reaches them), and the
  case-insensitive compare is ASCII folding, not the full Win32 table.
