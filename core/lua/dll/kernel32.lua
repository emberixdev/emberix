-- SPDX-License-Identifier: Apache-2.0
-- /System/Dll/kernel32.lua: the kernel32.dll module.
--
-- A system DLL is a Cinder module, not an image: there is no kernel32.dll file anywhere on
-- the system, and nothing is loaded from disk. Each export says where the call goes, in the
-- same three answers the API maps use, so the compiler and the validator are the ones that
-- already exist:
--
--   route      the export becomes exactly one Spark call
--   synthesize a named stand-in answers (the Cup's own clock, the personality's counters)
--   deny       the app gets PROHIBITED
--
-- A name that is not listed is not an export: GetProcAddress answers ERROR_PROC_NOT_FOUND.
map = {
  name = "kernel32",
  version = 1,
  api = "win32",
  calls = {
    -- files: every one is exactly one Spark file call
    { name = "CreateFileW", action = "route", spark = "file.open" },
    { name = "ReadFile", action = "route", spark = "file.read" },
    { name = "WriteFile", action = "route", spark = "file.write" },
    { name = "CloseHandle", action = "route", spark = "file.close" },
    { name = "SetFilePointerEx", action = "route", spark = "file.seek" },
    { name = "GetFileSizeEx", action = "route", spark = "file.stat" },
    { name = "FindFirstFileW", action = "route", spark = "file.list" },
    { name = "CreateDirectoryW", action = "route", spark = "file.make" },
    { name = "DeleteFileW", action = "route", spark = "file.remove" },
    { name = "MoveFileExW", action = "route", spark = "file.rename" },
    { name = "FlushFileBuffers", action = "route", spark = "file.sync" },

    -- time
    { name = "GetSystemTimeAsFileTime", action = "route", spark = "time.now" },
    { name = "QueryPerformanceCounter", action = "route", spark = "time.mono" },
    { name = "Sleep", action = "route", spark = "time.sleep" },
    { name = "GetTickCount64", action = "route", spark = "time.mono" },

    -- the console: a program asks for the screen the Windows way, and the provider behind each
    -- name does the conversion (UTF-16 in, a count out, INPUT_RECORDs) that a route cannot.
    { name = "AllocConsole", action = "synthesize", provider = "cup-console-alloc" },
    { name = "GetStdHandle", action = "synthesize", provider = "cup-console-handle" },
    { name = "WriteConsoleW", action = "synthesize", provider = "cup-console-write" },
    { name = "ReadConsoleInputW", action = "synthesize", provider = "cup-console-read" },
    { name = "FreeConsole", action = "synthesize", provider = "cup-console-free" },
    { name = "GetConsoleMode", action = "synthesize", provider = "cup-console" },

    -- process and module identity: answered by the personality, never a real NT process
    { name = "GetCurrentProcessId", action = "synthesize", provider = "cup-id" },
    { name = "GetModuleHandleW", action = "synthesize", provider = "cup-image" },
    { name = "GetLastError", action = "synthesize", provider = "cup-last-error" },
    { name = "SetLastError", action = "synthesize", provider = "cup-last-error" },

    -- anything that would be a real process or a driver
    { name = "CreateProcessW", action = "deny", reason = "a program starts a Cup, not a process" },
    { name = "LoadDriver", action = "deny", reason = "no drivers from a program" },
  },
}
