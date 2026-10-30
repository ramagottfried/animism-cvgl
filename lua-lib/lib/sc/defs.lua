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
-- Pure: nothing here knows which defs exist, with ONE exception: `phrase`, the
-- only def with curve buffers. Its `val` takes a sc_lib.phrase{...} object, so
-- d.phrase accepts that object bare as its args (the short form) and lifts the
-- spec's pass-through controls (modDepth, loop, ...) into the stage args,
-- checked against the generated synth_controls manifest. Every other def's
-- names, args and the bus names come from the generated
-- proj/<name>/synth_types.lua, which LuaLS reads for the SynthDefs type below;
-- at runtime any name works.
--
-- No state, so there is nothing to reset when a cue reloads (lib/sc.lua clears
-- "lib.sc.defs" along with the other submodules, so an edit here is picked up).

local sc_phrase = require("lib.sc.phrase")

-- Lifts `val`'s pass-through controls into a NEW args table. Explicit args win
-- over a spec's extra (warned once per key); with the manifest available, a key
-- that is not a control of `phrase`, or that the curve/chain owns, is dropped
-- with a warning. Without it the extras pass through unchecked.
local warned_conflicts = {}
local function lift_phrase_extras(args)
    local p = args.val
    if not (sc_phrase.is_phrase(p) and p.extra) then return args end

    local ctl = require("lib.sc.args").get_synth_controls()
    local spec = ctl and ctl.phrase
    local out = {}
    for k, v in pairs(args) do out[k] = v end

    for k, v in pairs(p.extra) do
        if spec and (spec[k] == nil or sc_phrase.CURVE_CONTROLS[k]) then
            local allowed = {}
            for name in pairs(spec) do
                if not sc_phrase.CURVE_CONTROLS[name] then allowed[#allowed + 1] = name end
            end
            table.sort(allowed)
            printc("red", "[sc.lua] d.phrase: '" .. tostring(k) .. "' is not a pass-through control of "
                .. "the phrase def; dropped (allowed: " .. table.concat(allowed, ", ") .. ")")
        elseif args[k] ~= nil then
            if not warned_conflicts[k] then
                warned_conflicts[k] = true
                printc("red", "[sc.lua] d.phrase: '" .. k .. "' is given both in args and on the "
                    .. "sc_lib.phrase spec; the explicit arg wins")
            end
        else
            out[k] = v
        end
    end
    return out
end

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
            args = args or {}
            if name == "phrase" then
                if sc_phrase.is_phrase(args) then args = { val = args } end
                args = lift_phrase_extras(args)
            end
            t.args = args
            return t
        end
    end,
})

return defs
