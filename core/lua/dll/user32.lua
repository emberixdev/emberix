-- SPDX-License-Identifier: Apache-2.0
-- /System/Dll/user32.lua: the user32.dll module.
--
-- Windows' window manager is not here yet, so most of this module is honest about it: the
-- calls that only report information are synthesized from the personality, and the ones that
-- would create a window are denied until a window server exists.
map = {
  name = "user32",
  version = 1,
  api = "win32",
  calls = {
    { name = "GetSystemMetrics", action = "synthesize", provider = "personality-metrics" },
    { name = "GetDC", action = "synthesize", provider = "personality-dc" },
    { name = "ReleaseDC", action = "synthesize", provider = "personality-dc" },
    { name = "MessageBoxW", action = "synthesize", provider = "personality-message" },
    { name = "CreateWindowExW", action = "deny", reason = "there is no window server yet" },
    { name = "RegisterClassW", action = "deny", reason = "there is no window server yet" },
    { name = "GetMessageW", action = "deny", reason = "there is no window server yet" },
  },
}
