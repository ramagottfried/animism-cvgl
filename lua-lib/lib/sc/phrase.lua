-- lib.sc.phrase: Phrase (offset + scale x an optional breakpoint envelope), its
-- constructor (sc_lib.phrase) and methods. Pure data -- it reads no other
-- lib.sc submodule; only `expand` touches the engine, to resolve a bezier's name
-- through the `sc` global. Loaded through the lib.sc facade; see
-- lua-lib/lib/sc.lua.

local M = {}

local lib_vector = require("lib.vector")

-- ===========================================================================
-- Phrase: offset + scale x an optional breakpoint envelope
--
-- The `phrase` def reads a phrase as offset/scale plus, when scale wants one, a
-- pair of buffers -- x (phase) and y (value) -- via PhraseLookup.ar(phase,
-- xBuf, yBuf, ...). Two things about that pairing are easy to get wrong by
-- hand, so `Phrase` makes them structural rather than remembered:
--
--   1. PhraseLookup reads the table's length off its CONTENTS: the table ends
--      at the first strict decrease in x (equal x is a step). A pool slot is
--      128 frames and /b_setn only writes #data of them, so past the data the
--      slot holds whatever it held before -- on a recycled slot the previous
--      occupant's x, which can continue non-decreasingly from the new table's
--      last point and would then be played as part of it. `Phrase` appends one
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
--     local p = sc_lib.phrase(percEnvs.amp[0])
--     p.env.y = p.env.y * 0.8
--     p.env.y = vec.clip(p.env.y, 0, 1)
--
-- Anything richer than elementwise belongs in lib.Sequencer, not here.
-- See docs/phrase-param-design.md for the full constructor-shape spec.
-- ===========================================================================

-- The end-of-table mark PhraseLookup reads: one x frame strictly below the
-- point before it. x is a phase and never negative (Phrase:expand rejects a
-- negative first point), so -1 is below every real point.
local X_END = -1

local Phrase = {}
Phrase.__index = Phrase

-- Keys the constructor reads as the curve itself; the array part (pair list)
-- is the integer keys.
local CURVE_KEYS = { x = true, y = true, time = true, val = true,
    offset = true, scale = true, interp = true, norm = true, bezier = true, window = true }

-- Any other string key is a control of the `phrase` SynthDef that rides along
-- on the spec, stored as `extra` unvalidated: d.phrase (lib/sc/defs.lua) checks
-- it against the generated control manifest and lifts it into the stage args.

--- The controls of the `phrase` def that `expand` writes -- the curve
--- owns them, plus the chain-owned in/out -- so they cannot ride as extras.
--- Keep in step with `expand` below and the generator's PhraseSpecControls.
M.CURVE_CONTROLS = {
    ["in"] = true, out = true,
    offset = true, scale = true, xBuf = true, yBuf = true,
    cBuf = true, bezierBuf = true, interp = true,
    winOffset = true, winScale = true,
}

--- Collects `spec`'s non-curve string keys into a table, or nil when there are none.
local function collect_extra(spec)
    local extra
    for k, v in pairs(spec) do
        if type(k) == "string" and not CURVE_KEYS[k] then
            extra = extra or {}
            extra[k] = v
        end
    end
    return extra
end

local function copy_extra(extra)
    if not extra then return nil end
    local c = {}
    for k, v in pairs(extra) do c[k] = v end
    return c
end

--- True if `v` is a Phrase built by M.phrase.
function M.is_phrase(v)
    return type(v) == "table" and getmetatable(v) == Phrase
end

--- Builds a Phrase from any of:
---   M.phrase(1000)                              -- constant: {offset=1000, scale=0}
---   M.phrase{ offset = 0, scale = 1 }            -- plain offset/scale/interp
---   M.phrase{ x = {0, 0.5, 1}, y = {0, 1, 0} }    -- envelope, parallel arrays
---   M.phrase{ time = {...}, val = {...} }         -- envelope, aliases for x/y
---   M.phrase{ {0, 0}, {0.5, 1}, {1, 0} }          -- envelope, {phase,value} pairs
---   M.phrase{ y = {0, 1, 0} }                     -- y only: x = 0..n-1 (also val=, or M.phrase{0, 1, 0})
---   M.phrase{ x = {0, 2, 8}, y = {...}, norm = true } -- norm: x / last x, so it ends at phase 1
---   M.phrase{ bezier = "page~stave~env" }         -- a loaded Bezier buffer, by name
---   M.phrase{ bezier = "...", window = { 0.25, 0.5 } } -- reads bezier phase 0.25..0.5 over 0..1
---   M.phrase(existingPhrase)                      -- passthrough
--- x is in the input's own units (PhraseLookup does not normalize; loop wraps
--- at the last x). Generated x is sequence steps 0..n-1, for a counter. With
--- norm, for a phraseDriver's 0..1: interpolating (interp nil/true/nonzero)
--- puts the last point at 1; stepped (interp false/0) gives n equal steps.
--- An envelope shape defaults offset to 0 and scale to 1 (modulation around a
--- base), overridable by giving offset/scale alongside x/y in the same table.
--- A bezier is a Bezier curve read from a buffer the boot script loaded (a score's
--- exported curves, shared by name via /sampleMap); it defaults the same way,
--- takes no x/y, and its name is resolved at spawn, not here, so a buffer that
--- arrives after the cue loaded is picked up by the next spawn. A `window`
--- { p0, p1 } reads that span of the bezier over the phrase's 0..1 (p1 < p0 reads
--- it backwards); it is a bezier's only reshaping, and an x/y phrase refuses it.
--- docs/score-curve-buffers-plan.md.
--- @param spec number|PhraseSpecInput|PhraseSpec
--- @param opts? PhraseSpecOpts { time_key = "envX", val_key = "envY" } for synths
---        that do not name their curve controls xBuf / yBuf;
---        { interp = 0|1|boolean } to set the `phrase` def's stepped/linear flag
---        when `spec` itself carries none (e.g. a plain {x=, y=} table from
---        Sequencer:toXY, which has no opinion on playback interpolation) --
---        `spec.interp` always wins if both are given.
--- @return PhraseSpec
function M.phrase(spec, opts)
    if M.is_phrase(spec) then return spec --[[@as PhraseSpec]] end

    if type(spec) == "number" then
        return setmetatable({ offset = spec, scale = 0 }, Phrase)
    end

    if type(spec) ~= "table" then
        printc("red", "[sc.lua] phrase: expected a number or table, got " .. type(spec))
        return setmetatable({ offset = 0, scale = 0 }, Phrase)
    end

    local extra = collect_extra(spec)
    local xs, ys = spec.x or spec.time, spec.y or spec.val
    local is_pair_list = (xs == nil) and type(spec[1]) == "table"
    local is_num_list = (xs == nil) and ys == nil and type(spec[1]) == "number"
    local gen_x = (xs == nil) and (ys ~= nil or is_num_list)

    local interp = spec.interp
    if interp == nil and opts then interp = opts.interp end

    if spec.window ~= nil and spec.bezier == nil then
        error("sc_lib.phrase: window is for a bezier (bezier = <name>); an x/y phrase "
            .. "is reshaped by its points")
    end

    if spec.bezier ~= nil then
        local w = spec.window
        if w ~= nil and not (type(w) == "table" and type(w[1]) == "number"
                and type(w[2]) == "number" and w[3] == nil) then
            error("sc_lib.phrase: bezier '" .. tostring(spec.bezier) .. "': window must be "
                .. "{ p0, p1 }, two bezier phases, got " .. tostring(w))
        end
        if type(spec.bezier) ~= "string" or spec.bezier == "" then
            error("sc_lib.phrase: bezier must be a Bezier buffer's name, got "
                .. tostring(spec.bezier))
        end
        if xs or ys or is_pair_list or is_num_list then
            error("sc_lib.phrase: bezier '" .. spec.bezier .. "' is given together with x/y "
                .. "points; a phrase is one or the other")
        end
        return setmetatable({
            offset = spec.offset or 0,
            scale = spec.scale or 1,
            interp = interp,
            bezier = spec.bezier,
            window = w and { w[1], w[2] } or nil,
            extra = extra,
        }, Phrase)
    end

    if xs or is_pair_list or gen_x then
        local x, y = {}, {}
        if is_pair_list then
            for i, pair in ipairs(spec) do x[i], y[i] = pair[1], pair[2] end
        elseif gen_x then
            for i, v in ipairs((ys or spec) --[[@as number[] ]]) do y[i] = v end
            -- Sequence steps 0..n-1, so a counter indexes it directly. norm
            -- spreads them over a driver's 0..1: stepped divides by n (n
            -- equal-length steps), interpolated by n-1 (last point at 1).
            local n = #y
            local stepped = (interp == false or interp == 0)
            local div = 1
            if spec.norm then div = stepped and n or math.max(n - 1, 1) end
            for i = 1, n do x[i] = (i - 1) / div end
        else
            for i, v in ipairs(xs --[[@as number[] ]]) do x[i] = v end
            for i, v in ipairs(ys or {}) do y[i] = v end
        end

        if spec.norm and not gen_x and #x > 0 then
            local last = x[#x]
            if last > 0 then
                for i = 1, #x do x[i] = x[i] / last end
            else
                printc("yellow", "[sc.lua] phrase: norm needs a last x > 0 (got " .. tostring(last)
                    .. "); x left unchanged")
            end
        end

        if #x ~= #y then
            printc("red", "[sc.lua] phrase: x and y lengths differ (" .. #x .. " vs " .. #y
                .. "); the shorter one will read stale data")
        end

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
            extra = extra,
        }, Phrase)
    end

    return setmetatable({
        offset = spec.offset or 0,
        scale = spec.scale or 0,
        interp = interp,
        extra = extra,
    }, Phrase)
end

--- Resamples the envelope to `n` evenly spaced points, optionally through an
--- easing function applied to each segment's phase. This is how curves are
--- supported: the `phrase` def only interpolates linearly, so a curve is baked into
--- extra points here rather than needing anything server-side.
--- Errors -- deliberately not a silent no-op -- if this Phrase has no envelope.
--- @return PhraseSpec
--- @param n? integer  point count (default 32, at least 2)
--- @param ease? EasingFn  applied to each point's phase (0..1) before sampling; nil is linear
function Phrase:resample(n, ease)
    if not self.env then
        error("[sc.lua] Phrase:resample called on a Phrase with no envelope ("
            .. (self.bezier and ("bezier '" .. self.bezier .. "', whose shape is its buffer")
                or "offset/scale only") .. ") -- nothing to resample")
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

    local out = M.phrase({ x = nx, y = ny, offset = self.offset, scale = self.scale, interp = self.interp },
        { time_key = self.time_key, val_key = self.val_key })
    out.extra = copy_extra(self.extra)
    return out
end

--- Mirrors the envelope in phase. Returns a new Phrase. A bezier is mirrored by
--- swapping its window's ends (no window is { 0, 1 }), its buffer untouched.
--- Errors -- deliberately not a silent no-op -- if this Phrase has neither.
--- @return PhraseSpec
function Phrase:reverse()
    if self.bezier then
        local w = self.window or { 0, 1 }
        return setmetatable({
            offset = self.offset,
            scale = self.scale,
            interp = self.interp,
            bezier = self.bezier,
            window = { w[2], w[1] },
            extra = copy_extra(self.extra),
        }, Phrase)
    end
    if not self.env then
        error("[sc.lua] Phrase:reverse called on a Phrase with no envelope ("
            .. "offset/scale only) -- nothing to reverse")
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
    local out = M.phrase({ x = nx, y = ny, offset = self.offset, scale = self.scale, interp = self.interp },
        { time_key = self.time_key, val_key = self.val_key })
    out.extra = copy_extra(self.extra)
    return out
end

--- A bezier phrase's bufnum, looked up by name in the engine's sample map (the
--- boot script shares it as /sampleMap). Returns nil and the reason when the
--- name is unknown -- the map answers 0, the null buffer, which is never sent
--- as a bezier. Errors if this Phrase is not a bezier. spawn calls this before
--- `expand` so an unloaded bezier refuses the spawn instead of throwing.
--- @param base string  the args key, for the message
--- @return integer|nil id
--- @return string|nil why
function Phrase:resolveBezier(base)
    if not self.bezier then error("[sc.lua] Phrase:resolveBezier called on a Phrase with no bezier") end
    local id = sc:getSampleBufferIdByName(self.bezier)
    if id and id > 0 then return id end
    return nil, string.format("sc_lib.phrase '%s': no bezier buffer named '%s' -- is the boot "
        .. "script's curves SampleManager loaded and shared (/sampleMap)?",
        tostring(base), self.bezier)
end

--- A copy of this bezier phrase with the bezier removed: offset, scale, interp
--- and extras kept, so it reads the null buffer and holds at its offset. What
--- sc_lib.chain plays in place of a bezier that is not loaded (a dropped
--- connection, like a dangling `to`).
--- @return PhraseSpec
function Phrase:withoutBezier()
    return setmetatable({
        offset = self.offset,
        scale = self.scale,
        interp = self.interp,
        extra = copy_extra(self.extra),
    }, Phrase)
end

--- Expands into the `phrase` def's curve controls: offset/scale/interp and
--- xBuf/yBuf (or bezierBuf). `extra` is not emitted: those are plain controls
--- (d.phrase lifts them). `base` is the args key, used only to name the phrase
--- in error messages. See docs/phrase-param-design.md.
---
--- The x table is checked and closed HERE, not at construction, so that
--- manipulating x afterwards (e.g. `p.env.x = p.env.x * 0.5`) can neither
--- rescale the end mark nor slip an out-of-order point past the check. An x
--- that decreases anywhere is an error, not a warning: PhraseLookup would
--- read the decrease as the end of the table and play the truncated
--- envelope with no report anywhere a cue author can see.
---
--- A bezier is resolved to its bufnum HERE, through the engine's name map, and
--- sent as `bezierBuf`. An unknown name is an error: the lookup returns
--- 0, the null buffer, and nothing falls back to sampling the curve. A window
--- { p0, p1 } is sent as `winOffset` = p0, `winScale` = p1 - p0.
--- @param base string  the args key, e.g. "val" (messages only)
--- @return table<string, any> map of { [argName] = value }
function Phrase:expand(base)
    local out = {
        offset = self.offset,
        scale = self.scale,
    }
    if self.interp ~= nil then out.interp = self.interp end

    if self.bezier then
        local id, why = self:resolveBezier(base)
        if not id then error(why) end
        out.bezierBuf = id
        if self.window then
            out.winOffset = self.window[1]
            out.winScale = self.window[2] - self.window[1]
        end
    end

    if self.env then
        local time_key = self.time_key or "xBuf"
        local val_key = self.val_key or "yBuf"

        local n = #self.env.x
        if n > 0 then
            local x, y = {}, {}
            for i = 1, n do x[i], y[i] = self.env.x[i], self.env.y[i] end

            if x[1] < 0 then
                error(string.format("sc_lib.phrase '%s': x[1] is %s -- x is a phase and starts at 0",
                    tostring(base), tostring(x[1])))
            end
            for i = 2, n do
                if x[i] < x[i - 1] then
                    error(string.format(
                        "sc_lib.phrase '%s': x must not decrease, but x[%d] = %s < x[%d] = %s",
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

return M
