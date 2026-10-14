-- lib.sc.defs: a stage constructor per SynthDef, for editor autocompletion.
--
--     local d = require("lib.sc.defs")
--     d.tb303Filter("flt", { cutoff = 800 }, { to = "mainPre" })
--
-- name first (what other stages' `to` points at), then the def's args, then
-- the rest of the stage (`to`, ...).
--
-- returns the ordinary stage table { def = "tb303Filter", name = "flt",
-- to = "mainPre", args = { cutoff = 800 } } that sc_lib.chain takes unchanged.
-- Pure: nothing here knows which defs exist. The def names, their args and the
-- bus names come from the generated proj/<name>/synth_types.lua, which LuaLS
-- reads for the SynthDefs type below; at runtime any name works.
--
-- No state, so there is nothing to reset when a cue reloads (lib/sc.lua clears
-- "lib.sc.defs" along with the other submodules, so an edit here is picked up).

--- Stage constructors, one per loaded SynthDef: `d.<def>(name, args?, opts?)`
--- returns `{ def = "<def>", name = name, args = args, to = opts.to, ... }`,
--- the stage table `sc_lib.chain` takes. Throws if `name` is not a string, or
--- if `opts` also has a `name`.
---@type SynthDefs
local defs = setmetatable({}, {
    __index = function(_, name)
        return function(stageName, args, stage)
            if type(stageName) ~= "string" then
                error(("d.%s: first argument is the stage name, got %s")
                    :format(name, type(stageName)), 2)
            end
            if stage and stage.name ~= nil then
                error(("d.%s(\"%s\", ...): name goes first, not in the options table")
                    :format(name, stageName), 2)
            end
            local t = {}
            for k, v in pairs(stage or {}) do t[k] = v end
            t.def = name
            t.name = stageName
            t.args = args or {}
            return t
        end
    end,
})

return defs
