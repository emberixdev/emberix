-- SPDX-License-Identifier: Apache-2.0
-- /Shapes/Api/posix.lua: where a Unix-style app's calls go.
map = {
  name = "POSIX",
  version = 1,
  api = "posix",
  calls = {
    { name = "open", action = "route", spark = "file.open" },
    { name = "read", action = "route", spark = "file.read" },
    { name = "write", action = "route", spark = "file.write" },
    { name = "close", action = "route", spark = "file.close" },
    { name = "lseek", action = "route", spark = "file.seek" },
    { name = "stat", action = "route", spark = "file.stat" },
    { name = "fstat", action = "route", spark = "file.stat" },
    { name = "opendir", action = "route", spark = "file.list" },
    { name = "readdir", action = "route", spark = "file.list" },
    { name = "mkdir", action = "route", spark = "file.make" },
    { name = "unlink", action = "route", spark = "file.remove" },
    { name = "rename", action = "route", spark = "file.rename" },
    { name = "fsync", action = "route", spark = "file.sync" },

    { name = "clock_gettime", action = "route", spark = "time.now" },
    { name = "gettimeofday", action = "route", spark = "time.now" },
    { name = "nanosleep", action = "route", spark = "time.sleep" },

    { name = "mmap", action = "route", spark = "mem.map" },
    { name = "munmap", action = "route", spark = "mem.unmap" },
    { name = "mprotect", action = "route", spark = "mem.protect" },

    { name = "fork", action = "route", spark = "cup.create" },
    { name = "execve", action = "route", spark = "cup.start" },
    { name = "exit", action = "route", spark = "cup.exit" },
    { name = "waitpid", action = "route", spark = "cup.wait" },
    { name = "getpid", action = "route", spark = "cup.self" },
    { name = "ioctl", action = "route", spark = "device.ioctl" },

    { name = "getenv", action = "synthesize", provider = "cup-env" },
    { name = "gethostname", action = "synthesize", provider = "cup-name" },
    { name = "getrandom", action = "synthesize", provider = "cup-random" },

    { name = "ptrace", action = "deny", reason = "no debugging across cups" },
    { name = "mount", action = "deny", reason = "mounting is the owner's job, not an app's" },
    { name = "reboot", action = "deny", reason = "power control needs the owner" },
    { name = "init_module", action = "deny", reason = "no loadable kernel code" },
  },
}
