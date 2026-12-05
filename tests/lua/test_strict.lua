-- SPDX-License-Identifier: Apache-2.0
local H = require("harness")
local strict = require("ember.strict")

-- A system script runs in a locked environment: a typo is an error, not a silent nil.
local env = strict.environment({ say = function() end })
H.eq(type(env.say), "function", "provided names are visible")
H.raises(function() return env.missing end, "undeclared variable", "reading an undeclared name")
H.raises(function() env.missing = 1 end, "undeclared global", "creating a global")

H.raises(function() env.fresh = nil end, "undeclared global", "even assigning nil does not declare a name")

local base = { allowed = 1 }
local env2 = strict.environment(base)
env2.allowed = 2
H.eq(env2.allowed, 2, "names from the base table may be assigned")
H.eq(base.allowed, 1, "the base table is copied, not shared")

H.done("ember.strict")
