-- SPDX-License-Identifier: Apache-2.0
-- /Shapes/Api/win32.lua: where a Windows-style app's calls go.
-- Installed next to the Windows Classic Shape; the two together are the whole cup.
-- Names are matched case-insensitively. A call that is not listed here is DENIED:
-- an unknown import is not a licence to guess.
map = {
  name = "Win32",
  version = 1,
  api = "win32",
  calls = {
    -- files and folders: every one becomes exactly one Spark file call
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

    -- time: Ember Time answers, the Shape converts at the edge (ember.unixtime)
    { name = "GetSystemTimeAsFileTime", action = "route", spark = "time.now" },
    { name = "QueryPerformanceCounter", action = "route", spark = "time.mono" },
    { name = "Sleep", action = "route", spark = "time.sleep" },

    -- processes and memory: a Cup, never a real NT process
    { name = "CreateProcessW", action = "route", spark = "cup.create" },
    { name = "ExitProcess", action = "route", spark = "cup.exit" },
    { name = "WaitForSingleObject", action = "route", spark = "cup.wait" },
    { name = "GetCurrentProcessId", action = "route", spark = "cup.self" },
    { name = "VirtualAlloc", action = "route", spark = "mem.map" },
    { name = "VirtualFree", action = "route", spark = "mem.unmap" },
    { name = "VirtualProtect", action = "route", spark = "mem.protect" },

    -- the registry is a view of /Settings, layered and undoable
    { name = "RegOpenKeyExW", action = "route", spark = "setting.get" },
    { name = "RegQueryValueExW", action = "route", spark = "setting.get" },
    { name = "RegSetValueExW", action = "route", spark = "setting.set" },
    { name = "RegDeleteKeyW", action = "route", spark = "setting.set" },
    { name = "RegEnumKeyExW", action = "route", spark = "setting.list" },

    -- stand-ins that only exist inside the cup
    { name = "GetTickCount64", action = "synthesize", provider = "cup-clock" },
    { name = "GetModuleFileNameW", action = "synthesize", provider = "cup-image-path" },
    { name = "GetSystemDirectoryW", action = "synthesize", provider = "cup-system-path" },
    { name = "GetEnvironmentVariableW", action = "synthesize", provider = "cup-env" },

    -- clean refusals
    { name = "OpenProcess", action = "deny", reason = "cups cannot open each other" },
    { name = "TerminateProcess", action = "deny", reason = "no cross-cup process control" },
    { name = "NtQuerySystemInformation", action = "deny", reason = "kernel internals are not exposed" },
    { name = "DeviceIoControl", action = "deny", reason = "raw devices need a device capability" },
  },
}
