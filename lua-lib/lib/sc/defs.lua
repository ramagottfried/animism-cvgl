-- lib.sc.defs: a stage constructor per SynthDef, for editor autocompletion.
--
--     local d = require("lib.sc.defs")
--     d.tb303Filter({ cutoff = 800 }, { name = "flt", to = "mainPre" })
--
-- returns the ordinary stage table { def = "tb303Filter", name = "flt",
-- to = "mainPre", args = { cutoff = 800 } } that sc_lib.chain takes unchanged.
-- Pure: nothing here knows which defs exist. The def names, their args and the
-- bus names come from the generated proj/<name>/synth_types.lua, which LuaLS
-- reads for the SynthDefs type below; at runtime any name works.
--
-- No state, so there is nothing to reset when a cue reloads (lib/sc.lua clears
-- "lib.sc.defs" along with the other submodules, so an edit here is picked up).

---@type SynthDefs
local defs = setmetatable({}, {
    __index = function(_, name)
        return function(args, stage)
            local t = {}
            for k, v in pairs(stage or {}) do t[k] = v end
            t.def = name
            t.args = args or {}
            return t
        end
    end,
})

return defs
