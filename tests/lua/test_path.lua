-- SPDX-License-Identifier: Apache-2.0
local H = require("harness")
local path = require("ember.path")

-- Same rules as kernel/route/path.c: fold separators, drop "." and "", pop "..", keep case.
H.eq(path.normalize("Home//Sam/./Documents/"), "Home/Sam/Documents", "repeated and trailing separators")
H.eq(path.normalize("home\\sam\\documents", true), "home/sam/documents", "backslash for Windows Shapes")
H.eq(path.normalize("home\\sam", false), "home\\sam", "backslash is only a separator when asked")
H.eq(path.normalize("Home/Sam/../Sam/Notes"), "Home/Sam/Notes", "'..' pops")
H.eq(path.normalize(""), "", "the root normalizes to the empty string")
H.eq(path.normalize("/"), "", "a single slash is the root")
H.eq(path.normalize("Home/Sam"), "Home/Sam", "case is preserved")

local v, why = path.normalize("../Core/kernel")
H.is_nil(v, "'..' above the root"); H.ok(why:find("above the root", 1, true) ~= nil, "reason: " .. tostring(why))
H.is_nil(path.normalize("Home/\0Sam"), "NUL inside a path")
H.is_nil(path.normalize(string.rep("a/", 40) .. "a"), "more than 32 levels")
H.is_nil(path.normalize(string.rep("a", 600)), "longer than 512 bytes")

H.eq(path.join("Home/Sam", "Notes.txt"), "Home/Sam/Notes.txt", "join")
H.eq(path.join("", "Notes.txt"), "Notes.txt", "join onto the root")
H.eq(#path.components("Home/Sam/Notes.txt"), 3, "components")
H.eq(path.fold("Home/SAM/Notes"), "home/sam/notes", "fold for comparison")

H.done("ember.path")
