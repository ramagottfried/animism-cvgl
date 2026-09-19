-- File: lua-lib/lib/SvgScore.lua
--
-- From a drawn score (an svg-parse-to-data export) to synth parameters.
-- The layer between lib/Voices.lua and lib/sc.lua: Voices says which members
-- are sounding right now, sc_lib says how to spawn and drive a synth; this
-- resolves the score's differently-scoped sources -- a dynamic that stays in
-- force, a hairpin that crosses several notes, a curve drawn over a whole
-- stave -- into the args of each note that sits under them.
--
-- The cue decides three things and nothing else: WHICH score, which
-- instrument is WHICH synth (ORCH), and what the drawn dynamics MEAN (DYN).
--
--   local SvgScore = require("lib.SvgScore")
--   local player = SvgScore.load("exported-score"):player{ orch = ORCH, dyn = DYN }
--   -- on every "timer" tick:
--   player:tick(output, cueTime, analysis)
--   -- in cue.close:
--   player:stop(output)
--
-- The design, the rejected alternatives and the open items are in
-- docs/score-to-sound.md; this header only says what the code does.
--
-- WHAT `load` RESOLVES, ONCE, BEFORE ANYTHING PLAYS
--
--   Per voice, dynamics and hairpins compose into ONE piecewise-linear
--   expression BPF over the whole page: a dynamic is a breakpoint, a hairpin
--   says the segment between two of them RAMPS instead of steps, and the
--   ramp's own arrival is a breakpoint in its turn (so the hold after a
--   wedge holds what the wedge arrived at). Reading it:
--
--     level(t) = a ramp covering t      -> lerp
--                otherwise              -> the last breakpoint at or before t
--                nothing authored yet   -> dyn.mf
--
--   A ramp ends at the drawn tip (`endTime`); a WRITTEN hairpin (cresc. as
--   text) has no tip and ends at its `toTime`, the only end it has.
--
--   A `curve` member on a voice that also has notes is CONTEXT for them: it
--   is sliced over each note's span under the curve's name, which is the
--   synth arg by convention (`ORCH.<inst>.curves` aliases a page drawn before
--   that convention). A curve on a voice with NO notes is a sound of its own,
--   spawned over the stave's span. `xy` curves have no readout yet and are
--   skipped in both roles, loudly.
--
-- SLICING
--
--   The expression BPF is linear, so a note's slice is EXACT: its two
--   endpoints plus every knot strictly inside. A drawn curve is bezier and
--   sc_lib.param has no bezier form, so a curve slice is SAMPLED
--   (`curveSamples`, default 16, a fidelity knob only). A slice that is flat
--   within epsilon becomes a scalar param.
--
-- HANDLERS
--
--   `:player{ handlers = { note = { on=, hold=, off= }, curve = {...} } }`
--   merges per FUNCTION over `SvgScore.handlers`, so `note = { on = f }`
--   replaces only `on`. Every handler is `(v, r, output, analysis)`: `v` the
--   Voices record, `r` what the player resolved at the member's onset --
--   `inst`, `orch`, `params` (sc_lib.params keyed by synth arg), `dur` in
--   SECONDS, `role` for a curve ("context"|"standalone"|"xy"), and `key` when
--   the voice was spawned persistent. `r.trace` lists where each param came
--   from; `trace = true` prints it at every onset.
--
--   A `hold` handler on a type is what makes that type PERSISTENT: the player
--   spawns it with spawn_persistent and fills `r.key`, so `hold` can
--   set_persistent against it. No second flag. The default `off` frees a
--   persistent voice that is still registered -- the release for a note a
--   `hold` kept alive past its baked `dur`; one that ended itself has had its
--   key reclaimed on /n_end and is left alone. Override `off` for a tail
--   (`sc_lib.release`, a fade) when a hard free is wrong for the instrument.
--
--   `dynamic`, `hairpin`, `slur`, `rest` and a context `curve` are consumed
--   at load or carry no sound; they have no default handler, but a cue may
--   attach one to trace what was authored where.

local Sequencer = require("lib.Sequencer")
local Lookup    = Sequencer.Lookup
local sc_lib    = require("lib.sc")

local SvgScore = {}
SvgScore.__index = SvgScore

local EPS = 1e-9
local STEP = 1e-6 -- beats: how far before a knot the pre-step level is read

-- printc is an engine global; headless runs (drive.lua, the luajit test)
-- may not define it.
local function warn(msg)
    local pc = rawget(_G, "printc")
    if pc then pc("yellow", "[SvgScore] " .. msg) else print("[SvgScore] " .. msg) end
end

local function say(msg)
    local pc = rawget(_G, "printc")
    if pc then pc("cyan", "[SvgScore] " .. msg) else print("[SvgScore] " .. msg) end
end

local function lerp(a, b, t) return a + (b - a) * t end

-- ---------------------------------------------------------------------------
-- Construction
-- ---------------------------------------------------------------------------

--- Wraps an already-loaded stream. `info.bpm` (or `info.tempo.bpm`, the
--- sidecar's own shape) is the page tempo; `dyn` may be given here or later
--- through :player{} / :resolve().
---@param stream table the flat time-ordered export
---@param info table { bpm = , dyn = }
---@return table SvgScore
function SvgScore.new(stream, info)
    info = info or {}
    local bpm = info.bpm or (info.tempo and info.tempo.bpm)
    if bpm == nil then
        error("[SvgScore] no tempo: give { bpm = } (the -info sidecar's tempo.bpm)", 2)
    end
    local self = setmetatable({
        stream = stream,
        bpm = bpm,
        -- expr[inst] = { breakpoints = {{t=, value=, y=}}, ramps = {{t0=, t1=, from=, to=, y0=, y1=}} }
        expr = {},
        contextCurves = {},    -- [inst][name] = { t0=, duration=, lk= }
        standaloneCurves = {}, -- [inst][name] = { t0=, duration=, lk= }
        notesByInstrument = {},
        instruments = {},      -- every instrument that appears, in first-seen order
        dyn = nil,
        resolved = false,
    }, SvgScore)
    self:scan()
    if info.dyn then self:resolve(info.dyn) end
    return self
end

--- Loads `<name>.lua` and its `<name>-info.lua` sidecar off the package path
--- (a cue's own directory is on it). Both are un-cached first, so a re-export
--- is picked up by the cue reload that follows it.
---@param name string module name of the export, without ".lua"
---@param info? table overrides for SvgScore.new: { bpm = , dyn = }
---@return table SvgScore
function SvgScore.load(name, info)
    package.loaded[name] = nil
    package.loaded[name .. "-info"] = nil
    local stream = require(name)
    local ok, sidecar = pcall(require, name .. "-info")
    info = info or {}
    if info.bpm == nil then
        if not ok then
            error(("[SvgScore] no `%s-info` sidecar on the package path and no bpm given"):format(name), 2)
        end
        info.bpm = sidecar.tempo and sidecar.tempo.bpm
    end
    local score = SvgScore.new(stream, info)
    score.name = name
    return score
end

-- ---------------------------------------------------------------------------
-- The scan: two passes over the RAW stream (not Voices, which only exposes
-- what is sounding at one instant; a hairpin's `to` can sit far past its tip).
-- ---------------------------------------------------------------------------

local function ensureExpr(self, inst)
    self.expr[inst] = self.expr[inst] or { breakpoints = {}, ramps = {} }
    return self.expr[inst]
end

local function seen(self, inst)
    if inst and not self.instruments[inst] then
        self.instruments[inst] = true
        self.instruments[#self.instruments + 1] = inst
    end
end

function SvgScore:scan()
    -- Pass A: which instruments carry notes at all. A curve's classification
    -- depends on it, and a curve can sit earlier than the note that marks it.
    for _, group in ipairs(self.stream) do
        for _, m in ipairs(group.events) do
            seen(self, m.instrument)
            if m.type == "note" then self.notesByInstrument[m.instrument] = true end
        end
    end

    -- Pass B: expression breakpoints and ramps (values still the authored
    -- strings; :resolve() maps them through DYN), and curve classification.
    for _, group in ipairs(self.stream) do
        local t = group.time
        for _, m in ipairs(group.events) do
            if m.type == "dynamic" then
                local e = ensureExpr(self, m.instrument)
                e.breakpoints[#e.breakpoints + 1] = { t = t, value = m.value }
            elseif m.type == "hairpin" then
                -- The drawn tip is the arrival; a written hairpin has none and
                -- ends at its `toTime`, the only end the marking has.
                local t1 = m.endTime or m.toTime
                if t1 == nil then
                    warn(("hairpin on %s at %.3f has neither endTime nor toTime -- ignored"):format(
                        tostring(m.instrument), t))
                else
                    local e = ensureExpr(self, m.instrument)
                    e.ramps[#e.ramps + 1] = { t0 = t, t1 = t1, from = m.from, to = m.to }
                end
            elseif m.type == "curve" then
                local mode = m.lookup and m.lookup.path_mode
                if mode == "xy" then
                    warn(("curve %s %s at %.3f is xy -- skipped, no 2D readout yet"):format(
                        tostring(m.instrument), tostring(m.name), t))
                else
                    local entry = { t0 = t, duration = m.duration or 0, lk = Lookup:new(m.lookup) }
                    local bucket = self.notesByInstrument[m.instrument] and self.contextCurves
                                                                          or self.standaloneCurves
                    bucket[m.instrument] = bucket[m.instrument] or {}
                    bucket[m.instrument][m.name] = entry
                end
            end
        end
    end

    for _, e in pairs(self.expr) do
        table.sort(e.breakpoints, function(a, b) return a.t < b.t end)
        table.sort(e.ramps, function(a, b) return a.t0 < b.t0 end)
    end
end

--- Maps the authored dynamic strings through `dyn`, resolves every ramp's
--- numeric endpoints, and adds each ramp's arrival as a breakpoint. Called by
--- :player{}; public so the resolver can be read without a player.
---@param dyn table { ppp = 0.05, ..., mf = 0.5, ... } -- `mf` is the default level
---@return table self
function SvgScore:resolve(dyn)
    if dyn == nil then error("[SvgScore] resolve needs a dyn table", 2) end
    if dyn.mf == nil then
        warn("dyn has no `mf`; a note under nothing authored reads 0.5")
    end
    self.dyn = dyn
    self.defaultLevel = dyn.mf or 0.5

    -- The plain HOLD reading: the last breakpoint at or before t, ramps
    -- ignored. A ramp's missing endpoint falls back to this; using the full
    -- level() there would have the endpoint depend on itself.
    local function holdLevel(bps, t)
        local y
        for _, b in ipairs(bps) do
            if b.t <= t + EPS then if b.y ~= nil then y = b.y end else break end
        end
        return y or self.defaultLevel
    end

    for inst, e in pairs(self.expr) do
        -- Drop the arrival breakpoints of a previous resolve, keep the authored ones.
        local authored = {}
        for _, b in ipairs(e.breakpoints) do
            if b.value ~= nil then
                b.y = dyn[b.value]
                if b.y == nil then
                    warn(("dynamic '%s' (%s at %.3f) not in dyn -- ignored"):format(
                        tostring(b.value), inst, b.t))
                end
                authored[#authored + 1] = b -- a nil y is skipped by every reader
            end
        end
        for _, r in ipairs(e.ramps) do
            r.y0 = (r.from and dyn[r.from]) or holdLevel(authored, r.t0)
            r.y1 = (r.to and dyn[r.to]) or holdLevel(authored, r.t1)
            if r.from and dyn[r.from] == nil then
                warn(("hairpin from '%s' (%s at %.3f) not in dyn -- using the held level"):format(
                    r.from, inst, r.t0))
            end
            if r.to and dyn[r.to] == nil then
                warn(("hairpin to '%s' (%s at %.3f) not in dyn -- using the held level"):format(
                    r.to, inst, r.t0))
            end
        end
        for _, r in ipairs(e.ramps) do
            authored[#authored + 1] = { t = r.t1, y = r.y1, arrival = true }
        end
        table.sort(authored, function(a, b) return a.t < b.t end)
        e.breakpoints = authored
    end
    self.resolved = true
    return self
end

local function assertResolved(self, what)
    if not self.resolved then
        error(("[SvgScore] %s needs the expression BPF resolved: give `dyn` to :player{} or call :resolve(dyn)"):format(what), 3)
    end
end

-- ---------------------------------------------------------------------------
-- Reading
-- ---------------------------------------------------------------------------

--- The expression level of `inst` at beat `t`: a covering ramp, else the last
--- breakpoint at or before t, else dyn.mf.
---@param inst string
---@param t number beats
---@return number
function SvgScore:expression(inst, t)
    assertResolved(self, "expression")
    local e = self.expr[inst]
    if not e then return self.defaultLevel end
    for _, r in ipairs(e.ramps) do
        if t >= r.t0 - EPS and t <= r.t1 + EPS then
            if r.t1 > r.t0 then return lerp(r.y0, r.y1, (t - r.t0) / (r.t1 - r.t0)) end
            return r.y0
        end
    end
    local y
    for _, b in ipairs(e.breakpoints) do
        if b.t <= t + EPS then if b.y ~= nil then y = b.y end else break end
    end
    return y or self.defaultLevel
end

local function findCurve(self, inst, name)
    local c = self.contextCurves[inst] and self.contextCurves[inst][name]
    if c then return c, "context" end
    c = self.standaloneCurves[inst] and self.standaloneCurves[inst][name]
    if c then return c, "standalone" end
    return nil
end

--- The drawn curve `name` on `inst` read at beat `t`, or nil outside its
--- stave (no clamped edge value pretending to be a reading).
---@param inst string
---@param name string the curve's exported name
---@param t number beats
---@return number|nil
function SvgScore:curve(inst, name, t)
    local c = findCurve(self, inst, name)
    if not c or c.duration <= 0 then return nil end
    if t < c.t0 - EPS or t > c.t0 + c.duration + EPS then return nil end
    local phase = (t - c.t0) / c.duration
    if phase < 0 then phase = 0 elseif phase > 1 then phase = 1 end
    return c.lk:at(phase).y
end

--- EXACT slice of the expression BPF over [t0, t1]: the endpoints plus every
--- knot strictly inside, at their true phases. Flat within epsilon -> a
--- scalar param. Returns the param and a one-line trace of what it holds.
---@return table sc_lib.param, string trace
function SvgScore:sliceExpression(inst, t0, t1)
    assertResolved(self, "sliceExpression")
    local e = self.expr[inst]
    local xs, ys = {}, {}
    local span = (t1 > t0) and (t1 - t0) or 0

    local function push(t, y)
        xs[#xs + 1] = (span > 0) and ((t - t0) / span) or 0
        ys[#ys + 1] = y
    end

    push(t0, self:expression(inst, t0))
    if e and span > 0 then
        local knots = {}
        for _, b in ipairs(e.breakpoints) do
            if b.t > t0 + EPS and b.t < t1 - EPS then knots[#knots + 1] = b.t end
        end
        for _, r in ipairs(e.ramps) do
            if r.t0 > t0 + EPS and r.t0 < t1 - EPS then knots[#knots + 1] = r.t0 end
            if r.t1 > t0 + EPS and r.t1 < t1 - EPS then knots[#knots + 1] = r.t1 end
        end
        table.sort(knots)
        local last
        for _, t in ipairs(knots) do
            if last == nil or (t - last) > EPS then
                -- A dynamic STEPS: where the level just before the knot
                -- differs from the level at it, both go in, so the step
                -- stays a step rather than a ramp from the previous knot.
                local before, at = self:expression(inst, t - STEP), self:expression(inst, t)
                if math.abs(at - before) > 1e-6 then push(t - STEP, before) end
                push(t, at)
                last = t
            end
        end
    end
    push(t1, self:expression(inst, t1))

    local ymin, ymax = ys[1], ys[1]
    for _, y in ipairs(ys) do
        if y < ymin then ymin = y end
        if y > ymax then ymax = y end
    end
    if (ymax - ymin) < 1e-6 then
        return sc_lib.param(ys[1]), ("expr %.2f (flat)"):format(ys[1])
    end
    return sc_lib.param({ x = xs, y = ys }),
           ("expr %.2f..%.2f (%d pts)"):format(ymin, ymax, #ys)
end

--- SAMPLED slice of curve `name` over the note span [t0, t1], `samples`
--- intervals across the overlap with the curve's stave. Returns nil when
--- they do not overlap at all.
---@return table|nil sc_lib.param, string|nil trace
function SvgScore:sliceCurve(inst, name, t0, t1, samples)
    local c = findCurve(self, inst, name)
    if not c or c.duration <= 0 then return nil end
    samples = samples or 16
    local staveT1 = c.t0 + c.duration
    local lo, hi = math.max(t0, c.t0), math.min(t1, staveT1)
    if hi <= lo then return nil end

    local span = (t1 > t0) and (t1 - t0) or 0
    local xs, ys = {}, {}
    for i = 0, samples do
        local t = lo + (hi - lo) * (i / samples)
        local phase = (t - c.t0) / c.duration
        if phase < 0 then phase = 0 elseif phase > 1 then phase = 1 end
        xs[#xs + 1] = (span > 0) and ((t - t0) / span) or 0
        ys[#ys + 1] = c.lk:at(phase).y
    end
    return sc_lib.param({ x = xs, y = ys }),
           ("curve %s (sampled %d)"):format(name, #ys)
end

-- ---------------------------------------------------------------------------
-- Default handlers. Short and exported: the override idiom is copy, then edit,
-- or call one from inside an override after adjusting `r.params`.
-- ---------------------------------------------------------------------------

--- The args table the default spawn sends for a resolved `r`: the phrase
--- (dur + params), the ORCH entry's `send` as outAmpBuf, and its `args`
--- merged in. Hand it to sc_lib.describe(r.orch.def, SvgScore.spawnArgs(r))
--- to see the whole payload.
function SvgScore.spawnArgs(r)
    local o = r.orch
    local args = { sc_lib.phrase{ dur = r.dur, params = r.params } }
    for k, v in pairs(o.args or {}) do args[k] = v end
    if o.send then
        local mixed = sc_lib.mix(o.send)
        if next(mixed) ~= nil then args.outAmpBuf = mixed end
    end
    return args
end

local function spawnResolved(v, r, output)
    if not r.orch or not r.params then return end
    local params = { def = r.orch.def, args = SvgScore.spawnArgs(r) }
    if r.key then
        params.key = r.key
        v.data.node = sc_lib.spawn_persistent(output, params)
    else
        v.data.node = sc_lib.spawn(output, params)
    end
end

-- A persistent voice is the realtime one, and its `hold` may have kept it
-- alive past the baked `dur` (a longer dur set live, a looping def) -- so its
-- -1 is the release. A key the engine has already cleared on /n_end means the
-- node ended itself, and there is nothing to free. A transient voice always
-- ends itself.
local function releaseResolved(v, r, output)
    if not r or not r.key then return end
    local id = sc:persistentID(r.key, false)
    if id and id >= 0 then sc_lib.kill(output, r.key) end
end

SvgScore.handlers = {
    note = {
        on  = function(v, r, output) spawnResolved(v, r, output) end,
        off = function(v, r, output) releaseResolved(v, r, output) end,
    },
    -- Only a STANDALONE curve is a sound; a context curve was consumed into
    -- the notes on its voice at load.
    curve = {
        on = function(v, r, output)
            if r.role == "standalone" then spawnResolved(v, r, output) end
        end,
        off = function(v, r, output) releaseResolved(v, r, output) end,
    },
}

-- ---------------------------------------------------------------------------
-- The player
-- ---------------------------------------------------------------------------

local Player = {}
Player.__index = Player

local function mergeHandlers(defaults, overrides)
    local out = {}
    for typ, h in pairs(defaults) do
        out[typ] = { on = h.on, hold = h.hold, off = h.off }
    end
    for typ, h in pairs(overrides or {}) do
        out[typ] = out[typ] or {}
        for _, k in ipairs({ "on", "hold", "off" }) do
            if h[k] ~= nil then out[typ][k] = h[k] end
        end
    end
    return out
end

--- Builds a player over this score.
---@param opts table
---   orch          table   instrument -> { def=, send=, curves=, amp=, args=, ... } (required)
---   dyn           table   dynamic string -> level (required unless already resolved)
---   handlers      table   per-type { on=, hold=, off= } overrides, merged per function
---   trace         bool    print one line per onset naming each param's source
---   curveSamples  number  intervals per sampled curve slice (16)
---   start         number  beat the cue's t=0 maps to (0)
---   catchUp       bool    fire spans the playhead has already passed (false)
---   loop          bool    loop the cursor (false)
---@return table Player
function SvgScore:player(opts)
    opts = opts or {}
    if opts.dyn then self:resolve(opts.dyn) end
    assertResolved(self, "player")
    if opts.orch == nil then error("[SvgScore] player needs `orch`", 2) end

    local seq = Sequencer:new():from_array(self.stream, "time")
    local p = setmetatable({
        score = self,
        orch = opts.orch,
        handlers = mergeHandlers(SvgScore.handlers, opts.handlers),
        trace = opts.trace or false,
        curveSamples = opts.curveSamples or 16,
        start = opts.start or 0,
        seq = seq,
        voices = seq:voices{
            catchUp = opts.catchUp or false,
            cursor  = { loop = opts.loop or false },
        },
        nextKey = 0,
        warned = {},
    }, Player)

    -- Every instrument that will spawn needs an ORCH entry; say so once, up
    -- front, rather than once per note.
    for _, inst in ipairs(self.instruments) do
        local sounds = self.notesByInstrument[inst] or self.standaloneCurves[inst]
        if sounds and not p.orch[inst] then
            warn(("no ORCH entry for '%s' -- its notes/curves will not spawn"):format(inst))
        end
    end
    if p.trace then
        say(("%s: %d events, %d members, %.3f beats @ %g bpm = %.1fs; start=%.3f catchUp=%s loop=%s"):format(
            self.name or "score", #seq.sortedTimes, #p.voices.spans, seq:duration(), self.bpm,
            seq:duration() * 60 / self.bpm, p.start, tostring(opts.catchUp or false), tostring(opts.loop or false)))
        for inst, byName in pairs(self.contextCurves) do
            for name in pairs(byName) do
                local o = p.orch[inst]
                say(("context curve    %-4s %-10s -> %s"):format(inst, name, (o and o.curves and o.curves[name]) or name))
            end
        end
        for inst, byName in pairs(self.standaloneCurves) do
            for name in pairs(byName) do say(("standalone curve %-4s %s"):format(inst, name)) end
        end
    end
    return p
end

local function warnOnce(p, key, msg)
    if p.warned[key] then return end
    p.warned[key] = true
    warn(msg)
end

--- Resolves a member at its onset into `r`. Only a note and a standalone
--- curve get `params`/`dur`; everything else gets `inst`/`orch` alone.
function Player:resolve(v)
    local m = v.member
    local score = self.score
    local inst = m.instrument
    local o = self.orch[inst]
    local r = { inst = inst, orch = o, member = m, trace = {} }

    if m.type == "curve" then
        local mode = m.lookup and m.lookup.path_mode
        if mode == "xy" then r.role = "xy"; return r end
        r.role = score.notesByInstrument[inst] and "context" or "standalone"
        if r.role == "context" or not o then return r end
    elseif m.type ~= "note" then
        return r
    elseif not o then
        return r
    end

    r.params = {}
    r.dur = v.dur * 60 / score.bpm
    local aliases = o.curves or {}

    if m.type == "note" then
        if m.midi ~= nil then
            r.params.freq = sc_lib.param(m.midi)
            r.trace[#r.trace + 1] = ("freq <- midi %.2f"):format(m.midi)
        else
            warnOnce(self, "nomidi:" .. inst, ("%s has notes without midi -- freq not set"):format(inst))
        end
        local amp, how = score:sliceExpression(inst, v.t0, v.t1)
        r.params.amp = amp
        r.trace[#r.trace + 1] = "amp <- " .. how
        for name in pairs(score.contextCurves[inst] or {}) do
            local arg = aliases[name] or name
            local p, how2 = score:sliceCurve(inst, name, v.t0, v.t1, self.curveSamples)
            if p then
                r.params[arg] = p
                r.trace[#r.trace + 1] = arg .. " <- " .. how2
            end
        end
    else -- standalone curve
        local arg = aliases[m.name] or m.name
        local p, how = score:sliceCurve(inst, m.name, v.t0, v.t1, self.curveSamples)
        if p then
            r.params[arg] = p
            r.trace[#r.trace + 1] = arg .. " <- " .. how
        end
        if o.amp ~= nil then
            r.params.amp = sc_lib.param(o.amp)
            r.trace[#r.trace + 1] = ("amp <- orch.amp %.2f"):format(o.amp)
        else
            local amp, how2 = score:sliceExpression(inst, v.t0, v.t1)
            r.params.amp = amp
            r.trace[#r.trace + 1] = "amp <- " .. how2
        end
    end

    -- A `hold` handler on this type is the persistence switch.
    local h = self.handlers[m.type]
    if h and h.hold then
        self.nextKey = self.nextKey + 1
        r.key = ("%s.%s.%d"):format(inst, m.type, self.nextKey)
    end
    return r
end

local function traceLine(v, r)
    local m = v.member
    local head
    if m.type == "note" then
        head = ("on   %-4s midi=%-7s dur=%.3fs"):format(r.inst, tostring(m.midi), r.dur)
    else
        head = ("on   %-4s %s %-10s dur=%.3fs"):format(r.inst, m.type, tostring(m.name), r.dur)
    end
    if r.key then head = head .. "  key=" .. r.key end
    say(head .. "  " .. table.concat(r.trace, "  "))
end

--- One tick: converts cue time to beats, asks Voices, resolves each onset,
--- dispatches on/hold/off.
---@param output userdata|nil the MapOSC bundle
---@param cueTime number seconds since the cue began
---@param analysis any handed through to every handler
function Player:tick(output, cueTime, analysis)
    local beat = self.start + cueTime * self.score.bpm / 60
    for _, v in ipairs(self.voices:at(beat)) do
        local m = v.member
        local h = self.handlers[m.type]
        if v.state == 1 then
            local r = self:resolve(v)
            v.data.r = r
            if self.trace and r.params then traceLine(v, r) end
            if h and h.on then h.on(v, r, output, analysis) end
        elseif v.state == -1 then
            if h and h.off then h.off(v, v.data.r, output, analysis) end
        else
            if h and h.hold then h.hold(v, v.data.r, output, analysis) end
        end
    end
end

--- Ends every sounding voice through the same `off` handlers.
function Player:stop(output, analysis)
    for _, v in ipairs(self.voices:allOff()) do
        local h = self.handlers[v.member.type]
        if h and h.off then h.off(v, v.data.r, output, analysis) end
    end
end

return SvgScore
