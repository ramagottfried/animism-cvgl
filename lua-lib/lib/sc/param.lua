-- lib.sc.param: Param (offset + scale x an optional breakpoint envelope), its
-- constructor and methods, and the legacy phrase(cfg) helper. Pure data -- it
-- reads no other lib.sc submodule. Loaded through the lib.sc facade; see
-- lua-lib/lib/sc.lua.

local M = {}

local lib_vector = require("lib.vector")

-- ===========================================================================
-- Param: offset + scale x an optional breakpoint envelope
--
-- PhraseLib reads a phrase param as offset/scale plus, when scale wants one, a
-- pair of buffers -- x (phase) and y (value) -- via PhraseLookup.ar(phase,
-- xBuf, yBuf, ...). Two things about that pairing are easy to get wrong by
-- hand, so `Param` makes them structural rather than remembered:
--
--   1. PhraseLookup reads the table's length off its CONTENTS: the table ends
--      at the first strict decrease in x (equal x is a step). A pool slot is
--      128 frames and /b_setn only writes #data of them, so past the data the
--      slot holds whatever it held before -- on a recycled slot the previous
--      occupant's x, which can continue non-decreasingly from the new table's
--      last point and would then be played as part of it. `Param` appends one
--      x frame below every real point (X_END) after the data, so the table
--      always ends where the data does. Measured in the SC repo's
--      ugens/source/PhraseLookup/PhraseLookup_verify.scd, case 9b.
--
--   2. x and y must reach the server in the SAME bundle, or a swap can be read
--      as new-x-against-old-y for a control block, which is a wrong lookup
--      rather than a blend. Measured in tests/sc/test_xy_bundle_atomicity.scd
--      (0 mismatches bundled, 120 unbundled). Expanding a pair together keeps
--      both writes in one tick's bundle.
--
-- An envelope's x/y stay plain arrays carrying lib.vector's metatable, so all
-- the elementwise manipulation you'd want is already available:
--
--     local p = sc_lib.param(percEnvs.amp[0])
--     p.env.y = p.env.y * 0.8
--     p.env.y = vec.clip(p.env.y, 0, 1)
--
-- Anything richer than elementwise belongs in lib.Sequencer, not here.
-- See docs/phrase-param-design.md for the full constructor-shape spec.
-- ===========================================================================

-- The end-of-table mark PhraseLookup reads: one x frame strictly below the
-- point before it. x is a phase and never negative (Param:expand rejects a
-- negative first point), so -1 is below every real point.
local X_END = -1

local Param = {}
Param.__index = Param

--- True if `v` is a Param built by M.param.
function M.is_param(v)
    return type(v) == "table" and getmetatable(v) == Param
end

--- Builds a Param from any of:
---   M.param(1000)                              -- constant: {offset=1000, scale=0}
---   M.param{ offset = 0, scale = 1 }            -- plain offset/scale/interp
---   M.param{ x = {0, 0.5, 1}, y = {0, 1, 0} }    -- envelope, parallel arrays
---   M.param{ time = {...}, val = {...} }         -- envelope, aliases for x/y
---   M.param{ {0, 0}, {0.5, 1}, {1, 0} }          -- envelope, {phase,value} pairs
---   M.param(existingParam)                       -- passthrough
--- An envelope shape defaults offset to 0 and scale to 1 (modulation around a
--- base), overridable by giving offset/scale alongside x/y in the same table.
--- @param spec number|SynthParamSpec|SynthParam
--- @param opts? SynthParamOpts { time_key = "envX", val_key = "envY" } for synths
---        that do not follow the <name>_xBuf / <name>_yBuf convention;
---        { interp = 0|1|boolean } to set PhraseLib's stepped/linear flag
---        when `spec` itself carries none (e.g. a plain {x=, y=} table from
---        Sequencer:toXY, which has no opinion on playback interpolation) --
---        `spec.interp` always wins if both are given.
--- @return SynthParam
function M.param(spec, opts)
    if M.is_param(spec) then return spec --[[@as SynthParam]] end

    if type(spec) == "number" then
        return setmetatable({ offset = spec, scale = 0 }, Param)
    end

    if type(spec) ~= "table" then
        printc("red", "[sc.lua] param: expected a number or table, got " .. type(spec))
        return setmetatable({ offset = 0, scale = 0 }, Param)
    end

    local xs, ys = spec.x or spec.time, spec.y or spec.val
    local is_pair_list = (xs == nil) and type(spec[1]) == "table"

    if xs or is_pair_list then
        local x, y = {}, {}
        if is_pair_list then
            for i, pair in ipairs(spec) do x[i], y[i] = pair[1], pair[2] end
        else
            for i, v in ipairs(xs --[[@as number[] ]]) do x[i] = v end
            for i, v in ipairs(ys or {}) do y[i] = v end
        end

        if #x ~= #y then
            printc("red", "[sc.lua] param: x and y lengths differ (" .. #x .. " vs " .. #y
                .. "); the shorter one will read stale data")
        end

        local interp = spec.interp
        if interp == nil and opts then interp = opts.interp end

        return setmetatable({
            offset = spec.offset or 0,
            scale = spec.scale or 1,
            interp = interp,
            env = {
                x = lib_vector.setMetatable(x),
                y = lib_vector.setMetatable(y),
            },
            time_key = opts and opts.time_key or nil,
            val_key = opts and opts.val_key or nil,
        }, Param)
    end

    local interp = spec.interp
    if interp == nil and opts then interp = opts.interp end

    return setmetatable({
        offset = spec.offset or 0,
        scale = spec.scale or 0,
        interp = interp,
    }, Param)
end

--- Resamples the envelope to `n` evenly spaced points, optionally through an
--- easing function applied to each segment's phase. This is how curves are
--- supported: PhraseLib only interpolates linearly, so a curve is baked into
--- extra points here rather than needing anything server-side.
--- Errors -- deliberately not a silent no-op -- if this Param has no envelope.
--- @return SynthParam
--- @param n? integer  point count (default 32, at least 2)
--- @param ease? EasingFn  applied to each point's phase (0..1) before sampling; nil is linear
function Param:resample(n, ease)
    if not self.env then
        error("[sc.lua] Param:resample called on a Param with no envelope "
            .. "(offset/scale only) -- nothing to resample")
    end

    n = math.max(2, math.floor(n or 32))
    local e = self.env
    if #e.x < 2 then return self end

    local x0, x1 = e.x[1], e.x[#e.x]
    local nx, ny = {}, {}

    for i = 1, n do
        local t = x0 + ((i - 1) / (n - 1)) * (x1 - x0)

        -- locate the segment containing t
        local seg = #e.x - 1
        for j = 1, #e.x - 1 do
            if t <= e.x[j + 1] then seg = j break end
        end

        local span = e.x[seg + 1] - e.x[seg]
        local ph = (span > 0) and ((t - e.x[seg]) / span) or 0
        if ease then ph = ease(ph) end

        nx[i] = t
        ny[i] = e.y[seg] + (e.y[seg + 1] - e.y[seg]) * ph
    end

    return M.param({ x = nx, y = ny, offset = self.offset, scale = self.scale, interp = self.interp },
        { time_key = self.time_key, val_key = self.val_key })
end

--- Mirrors the envelope in phase. Returns a new Param. Errors -- deliberately
--- not a silent no-op -- if this Param has no envelope.
--- @return SynthParam
function Param:reverse()
    if not self.env then
        error("[sc.lua] Param:reverse called on a Param with no envelope "
            .. "(offset/scale only) -- nothing to reverse")
    end

    local e = self.env
    local n = #e.x
    if n == 0 then return self end

    local x1 = e.x[n]
    local nx, ny = {}, {}
    for i = 1, n do
        nx[i] = x1 - e.x[n - i + 1]
        ny[i] = e.y[n - i + 1]
    end
    return M.param({ x = nx, y = ny, offset = self.offset, scale = self.scale, interp = self.interp },
        { time_key = self.time_key, val_key = self.val_key })
end

--- Expands into the five real synth argument names PhraseLib expects.
--- `base` is the args key: "ampEnv" -> amp_offset/amp_scale/amp_xBuf/
--- amp_yBuf, and a key with no "Env" suffix is used as the prefix directly
--- ("amp" -> the same names). See docs/phrase-param-design.md.
---
--- The x table is checked and closed HERE, not at construction, so that
--- manipulating x afterwards (e.g. `p.env.x = p.env.x * 0.5`) can neither
--- rescale the end mark nor slip an out-of-order point past the check. An x
--- that decreases anywhere is an error, not a warning: PhraseLookup would
--- read the decrease as the end of the table and play the truncated
--- envelope with no report anywhere a cue author can see.
--- @param base string  the args key, e.g. "ampEnv" or "amp"
--- @return table<string, any> map of { [argName] = value }
function Param:expand(base)
    local prefix = tostring(base):gsub("Env$", "")

    local out = {
        [prefix .. "_offset"] = self.offset,
        [prefix .. "_scale"] = self.scale,
    }
    if self.interp ~= nil then out[prefix .. "_interp"] = self.interp end

    if self.env then
        local time_key = self.time_key or (prefix .. "_xBuf")
        local val_key = self.val_key or (prefix .. "_yBuf")

        local n = #self.env.x
        if n > 0 then
            local x, y = {}, {}
            for i = 1, n do x[i], y[i] = self.env.x[i], self.env.y[i] end

            if x[1] < 0 then
                error(string.format("sc_lib.param '%s': x[1] is %s -- x is a phase and starts at 0",
                    tostring(base), tostring(x[1])))
            end
            for i = 2, n do
                if x[i] < x[i - 1] then
                    error(string.format(
                        "sc_lib.param '%s': x must not decrease, but x[%d] = %s < x[%d] = %s",
                        tostring(base), i, tostring(x[i]), i - 1, tostring(x[i - 1])))
                end
            end

            x[n + 1] = X_END -- the end of the table; y needs no counterpart

            out[time_key] = x
            out[val_key] = y
        end
    end

    return out
end

-- ---------------------------------------------------------------------------
-- sc_lib.phrase(cfg): the shared-clock driver, made structural (LEGACY)
--
-- LEGACY: the counterpart of ~phraseLib.phrase(cfg), for a body that carries
-- its phrases IN-DEF as controls. No current body does -- bodies take plain
-- controls and phrases come from chain stages (sc_lib.chain / map; see SC
-- docs/phrase-chain-plan.md). Kept as a historical option.
--
-- Mirrors ~phraseLib.phrase(cfg)'s shape on the SC side: `dur` is the phrase
-- clock every param in `params` is read against, kept structurally separate
-- from a plain scalar control (`henonFreq_mode`) or a non-phrase buffer arg
-- (`bufNum`) rather than being one more sibling key in a flat args table.
-- Combine the two via array-part splicing in resolve_args -- see
-- docs/phrase-param-design.md.
-- ---------------------------------------------------------------------------

--- @param cfg table { dur=, durName=(e.g. granubuf's "macroDur"), loop=,
---        trig=, start=, ["end"]=, params={ name = M.param(...), ... } }
--- @return table flat map of driver + expanded param controls
function M.phrase(cfg)
    if cfg.dur == nil then
        printc("red", "[sc.lua] phrase: needs `dur`")
    end

    local out = { [cfg.durName or "dur"] = cfg.dur }
    if cfg.loop ~= nil then out.loop = cfg.loop end
    if cfg.trig ~= nil then out.t_trig = cfg.trig end
    if cfg.start ~= nil then out.phraseStart = cfg.start end
    if cfg["end"] ~= nil then out.phraseEnd = cfg["end"] end

    for name, p in pairs(cfg.params or {}) do
        for k, v in pairs(M.param(p):expand(name)) do out[k] = v end
    end

    return out
end

return M
