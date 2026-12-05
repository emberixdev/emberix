-- SPDX-License-Identifier: Apache-2.0
-- /Shapes/unix-style.lua: how a Unix-style app sees Emberix.

shape = { name = "Unix Style", version = 1 }

rules = {
  { match = "/home/%user%/*", action = "route", to = "/Home/%user%/*" },
  { match = "/usr/*",         action = "route", to = "/Core/Unix/usr/*" },
  { match = "/bin/*",         action = "route", to = "/Core/Unix/bin/*" },
  { match = "/etc/*",         action = "route", to = "/Settings/unix/*", layered = true },
  { match = "/tmp/*",         action = "route", to = "/Temp/*" },
  { match = "/dev/*",         action = "synthesize", to = "device-nodes" },
  { match = "/proc/*",        action = "synthesize", to = "process-info" },
  { match = "/root/*",        action = "deny" },
}
