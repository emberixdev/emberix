-- SPDX-License-Identifier: Apache-2.0
-- /Shapes/windows-classic.lua: how a Windows-style app sees Emberix.
-- Most specific rule wins. No rule means Deny.

shape = { name = "Windows Classic", version = 1, backslash = true }

rules = {
  { match = "C:\\Windows\\System32\\*", action = "deny" },
  { match = "C:\\Windows\\explorer.exe", action = "synthesize", to = "desktop-shell" },
  { match = "C:\\Windows\\*", action = "route", to = "/Core/Windows/*" },
  { match = "C:\\Users\\%user%\\*", action = "route", to = "/Home/%user%/*" },
  { match = "C:\\Program Files\\*", action = "route", to = "/Apps/*" },
  { match = "C:\\Temp\\*", action = "route", to = "/Temp/*" },
  { match = "HKCU\\Software\\*", action = "route", to = "/Settings/apps/*", layered = true },
  { match = "HKLM\\*", action = "deny" },
}
