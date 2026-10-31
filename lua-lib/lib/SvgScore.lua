-- File: lua-lib/lib/SvgScore.lua
--
-- From a drawn score (an svg-parse-to-data export) to synth parameters.
-- The layer between lib/Voices.lua and lib/sc.lua: Voices says which members
-- are sounding right now, sc_lib says how to spawn and drive a synth; this
-- resolves the score's differently-scoped sources -- a dynamic that stays in
-- force, a hairpin that crosses several notes, a curve drawn over a whole
-- stave -- into the facts of each note that sits under them. The cue decides
-- WHICH score and WHICH instrument plays each stave (ORCH); an instrument
-- definition decides what its notation means (§1 of the doc) -- the library
-- never spawns and never maps a curve to a synth arg.
--
--   local SvgScore = require("lib.SvgScore")
--   local player = SvgScore.load("exported-score-sequence", { score = "exported-score" })
--                    :player{ orch = ORCH, trace = true }
--   -- on every "timer" tick:
--   player:tick(event, analysis, output, state, cueTime, pieceTime, source)
--   -- in cue.close:
--   player:stop(output)
--
-- The design, the rejected alternatives and the open items are in
-- docs/score-to-sound.md; this header only says what the code does.
--
-- WHAT `resolve(orch)` RESOLVES, ONCE, BEFORE ANYTHING PLAYS
--
--   Per voice, dynamics and hairpins compose into ONE piecewise-linear
--   expression BPF over the whole page, through that instrument's own `dyn`:
--   a dynamic is a breakpoint, a hairpin says the segment between two of them
--   RAMPS instead of steps, and the ramp's own arrival is a breakpoint in its
--   turn (so the hold after a wedge holds what the wedge arrived at). Reading it:
--
--     level(t) = a ramp covering t      -> lerp
--                otherwise              -> the last breakpoint at or before t
--                nothing authored yet   -> dyn.mf
--
--   A ramp ends at the drawn tip (`endTime`); a WRITTEN hairpin (cresc. as
--   text) has no tip and ends at its `toTime`, the only end it has.
--
--   A note's PITCH is a function of time over the note, `r.pitch`, beside the
--   scalar `r.midi`: flat at `r.midi` for an ordinary note, the drawn curve
--   where a `gliss~` is drawn. The export hands the gliss over in staff
--   steps from the head with the diatonic ladder beside it (`semitones`), and
--   the ladder is applied per sample here -- it is nonlinear (E->F is one
--   semitone over one step, F->G two), so it cannot be applied to the bezier's
--   control points without bending the curve.
--
--   A `curve` member on a voice that also has notes is CONTEXT for them: it
--   is sliced over each note's span under its drawn name, `r.curves.<name>`
--   -- which synth arg that drives, and at what range, is the instrument's
--   line, not the library's. A curve on a voice with NO notes is a sound of
--   its own, spawned over the stave's span, role "standalone". `xy` curves
--   have no readout yet and are skipped in both roles, loudly.
--
-- SLICING
--
--   The expression BPF is linear, so a note's slice is EXACT: its two
--   endpoints plus every knot strictly inside. A drawn curve is bezier and
--   server holds the curve's exact Bezier packing (`lookup.buffer`), so a
--   curve is not sliced: `curveWindow` names that buffer and the phase
--   window the note covers. A slice that is flat within epsilon becomes a
--   scalar param. (`curveSamples`, default 16, now only samples a gliss.)
--
-- HANDLERS
--
--   Every ORCH entry is a plain instrument definition: `dyn` (required),
--   `on` (required), `hold`/`off` (optional). `on`/`hold`/`off` all take
--   `(v, r, tick)` -- `v` the Voices record, `r` what the player resolved at
--   the member's onset (`inst`, `orch`, `member`, `role`, `midi`, `pitch`,
--   `dur` seconds, `expr`, `dynamics`, `curves`, `key`, `score`, `trace`), `tick`
--   the cue's own `update` arguments by name plus `scoreTime`. A `hold` on
--   the entry is what makes that instrument's voices PERSISTENT: the player
--   spawns with a filled `r.key`, so `hold` can set against it.
--   `SvgScore.defaultOff` -- releases a persistent voice still registered --
--   is the only default, used when the entry has no `off` of its own.
--
--   `dynamic`, `hairpin`, `slur`, `rest` and a context `curve` never reach an
--   instrument; they are consumed at load or carry no sound of their own.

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
--- shape of the score file's `info`) is the page tempo; `orch` may be given here or later
--- through :player{} / :resolve().
---@param stream table the flat time-ordered export
---@param info table { bpm = , orch = }
---@return table SvgScore
function SvgScore.new(stream, info)
    info = info or {}
    local bpm = info.bpm or (info.tempo and info.tempo.bpm)
    if bpm == nil then
        error("[SvgScore] no tempo: give { bpm = } (the score file's info.tempo.bpm)", 2)
    end
    local self = setmetatable({
        stream = stream,
        bpm = bpm,
        -- expr[inst] = { breakpoints = {{t=, value=, y=}}, ramps = {{t0=, t1=, from=, to=, y0=, y1=}} }
        expr = {},
        contextCurves = {},    -- [inst][name] = { { t0=, duration=, lk= }, ... } by t0
        standaloneCurves = {}, -- [inst][name] = { { t0=, duration=, lk=, buffer= }, ... } by t0
        contextLines = {},     -- [inst][name] = { { buffer=, t0=, duration=, entries= }, ... } by t0
        standaloneLines = {},  -- same, for standaloneCurves
        notesByInstrument = {},
        instruments = {},      -- every instrument that appears, in first-seen order
        orch = nil,
        defaultLevel = {},     -- [inst] = dyn.mf
        resolved = false,
    }, SvgScore)
    self:scan()
    if info.orch then self:resolve(info.orch) end
    return self
end

--- Loads a sequence export, and optionally its score, off the package path
--- (a cue's own directory is on it), each by the module name the caller
--- gives: nothing is derived from the other, so a renamed export fails at the
--- call that names it rather than inside a suffix rule. Both are un-cached
--- first, so a re-export is picked up by the cue reload that follows it.
--- svg-parse-to-data writes `<score>-sequence.lua` (the flat stream, what this
--- plays) beside `<score>.lua` (the score: `info`, `systems`, `modules` -- NOT a
--- stream). Only `score.info.tempo` is read here.
---
---   SvgScore.load("exported-score-sequence", { score = "exported-score" })
---   SvgScore.load("exported-score-sequence", { bpm = 50 })
---@param name string module name of the sequence export, without ".lua"
---@param info? table { score = module name, bpm = , orch = }; a stated bpm
---  wins over the score's tempo, and one of the two is required
---@return table SvgScore
function SvgScore.load(name, info)
    info = info or {}
    package.loaded[name] = nil
    local stream = require(name)
    if info.score then
        package.loaded[info.score] = nil
        local score = require(info.score)
        local tempo = score.info and score.info.tempo
        if info.bpm == nil then info.bpm = tempo and tempo.bpm end
    end
    if info.bpm == nil then
        error(("[SvgScore] no bpm for `%s`: pass { score = \"<score>\" } or { bpm = }"):format(name), 2)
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
    -- strings; :resolve() maps them through each instrument's dyn), and
    -- curve classification.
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
                    local buffer = m.lookup and m.lookup.buffer
                    if buffer == nil then
                        error(("[SvgScore] curve %s on %s (stave at %.3f) has no lookup.buffer -- "
                               .. "stale export; re-export with svg-parse-to-data (export_all)"):format(
                            tostring(m.name), tostring(m.instrument), t), 0)
                    end
                    local entry = { t0 = t, duration = m.duration or 0, lk = Lookup:new(m.lookup),
                                    buffer = buffer }
                    local bucket = self.notesByInstrument[m.instrument] and self.contextCurves
                                                                          or self.standaloneCurves
                    -- A LIST per name, not one entry: a multi-page score draws
                    -- the same stave (`breath`, `env`) once per page, and the
                    -- last one overwriting the rest read page 1 as "off the
                    -- stave" -> nil. Which instance a reading takes is
                    -- decided by time in findCurve.
                    bucket[m.instrument] = bucket[m.instrument] or {}
                    local list = bucket[m.instrument][m.name] or {}
                    list[#list + 1] = entry
                    bucket[m.instrument][m.name] = list
                end
            end
        end
    end

    for _, e in pairs(self.expr) do
        table.sort(e.breakpoints, function(a, b) return a.t < b.t end)
        table.sort(e.ramps, function(a, b) return a.t0 < b.t0 end)
    end
    for _, bucket in ipairs({ self.contextCurves, self.standaloneCurves }) do
        for _, byName in pairs(bucket) do
            for _, list in pairs(byName) do
                table.sort(list, function(a, b) return a.t0 < b.t0 end)
            end
        end
    end
    -- A LINE is every stave entry sharing one server buffer: a curve that
    -- continues across a system break is one Bezier packing, so one window.
    local function buildLines(bucket, out)
        for inst, byName in pairs(bucket) do
            out[inst] = {}
            for name, list in pairs(byName) do
                local byBuf, lines = {}, {}
                for _, e in ipairs(list) do
                    local ln = byBuf[e.buffer]
                    if not ln then
                        ln = { buffer = e.buffer, t0 = e.t0, duration = 0, entries = {} }
                        byBuf[e.buffer] = ln
                        lines[#lines + 1] = ln
                    end
                    ln.t0 = math.min(ln.t0, e.t0)
                    ln.duration = ln.duration + e.duration
                    ln.entries[#ln.entries + 1] = e
                end
                table.sort(lines, function(a, b) return a.t0 < b.t0 end)
                out[inst][name] = lines
            end
        end
    end
    buildLines(self.contextCurves, self.contextLines)
    buildLines(self.standaloneCurves, self.standaloneLines)
end

--- Maps each instrument's authored dynamic strings through its own
--- `orch[inst].dyn`, resolves every ramp's numeric endpoints, and adds each
--- ramp's arrival as a breakpoint. Called by :player{}; public so the level
--- functions can be read with no player.
---@param orch table instrument -> { dyn = { ppp = 0.05, ..., mf = 0.5, ... }, ... } -- `dyn.mf` is the default level
---@return table self
function SvgScore:resolve(orch)
    if orch == nil then error("[SvgScore] resolve needs an orch table", 2) end
    self.orch = orch

    -- The plain HOLD reading: the last breakpoint at or before t, ramps
    -- ignored. A ramp's missing endpoint falls back to this; using the full
    -- level() there would have the endpoint depend on itself.
    local function holdLevel(inst, bps, t)
        local y
        for _, b in ipairs(bps) do
            if b.t <= t + EPS then if b.y ~= nil then y = b.y end else break end
        end
        return y or self.defaultLevel[inst] or 0.5
    end

    -- An instrument with no orch entry keeps y = nil on its breakpoints, and
    -- every reader falls back to 0.5.
    for inst, e in pairs(self.expr) do
        local dyn = orch[inst] and orch[inst].dyn
        if dyn ~= nil then
            if dyn.mf == nil then
                warn(("%s: dyn has no `mf`; a note under nothing authored reads 0.5"):format(inst))
            end
            self.defaultLevel[inst] = dyn.mf or 0.5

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
                r.y0 = (r.from and dyn[r.from]) or holdLevel(inst, authored, r.t0)
                r.y1 = (r.to and dyn[r.to]) or holdLevel(inst, authored, r.t1)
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
    end
    self.resolved = true
    return self
end

local function assertResolved(self, what)
    if not self.resolved then
        error(("[SvgScore] %s needs the expression BPF resolved: give `orch` to :player{} or call :resolve(orch)"):format(what), 3)
    end
end

-- ---------------------------------------------------------------------------
-- Reading. Every public reader takes SCORE SECONDS; storage stays in beats.
-- ---------------------------------------------------------------------------

local function toBeat(self, s) return s * self.bpm / 60 end

--- The expression level of `inst` at beat `t`: a covering ramp, else the last
--- breakpoint at or before t, else dyn.mf (or 0.5 with no orch entry).
local function expressionAtBeat(self, inst, t)
    local e = self.expr[inst]
    local dyn = self.orch and self.orch[inst] and self.orch[inst].dyn
    if not e or not dyn then return self.defaultLevel[inst] or 0.5 end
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
    return y or self.defaultLevel[inst] or 0.5
end

--- The expression level of `inst` at score second `t`.
---@param inst string
---@param t number score seconds
---@return number
function SvgScore:expression(inst, t)
    assertResolved(self, "expression")
    return expressionAtBeat(self, inst, toBeat(self, t))
end

--- The instance of curve `name` on `inst` whose stave overlaps beats
--- [bt0, bt1] (a point when bt1 == bt0), or nil. Instances are sorted by
--- t0, so where two overlap the earlier one is read.
local function pickInstance(list, bt0, bt1)
    if not list then return nil end
    for _, c in ipairs(list) do
        if c.duration > 0 and bt1 >= c.t0 - EPS and bt0 <= c.t0 + c.duration + EPS then
            return c
        end
    end
    return nil
end

local function findCurve(self, inst, name, bt0, bt1)
    local c = pickInstance(self.contextCurves[inst] and self.contextCurves[inst][name], bt0, bt1)
    if c then return c, "context" end
    c = pickInstance(self.standaloneCurves[inst] and self.standaloneCurves[inst][name], bt0, bt1)
    if c then return c, "standalone" end
    return nil
end

--- The drawn curve `name` on `inst` read at score second `t`, or nil outside
--- its stave (no clamped edge value pretending to be a reading).
---@param inst string
---@param name string the curve's exported name
---@param t number score seconds
---@return number|nil
function SvgScore:curve(inst, name, t)
    local beat = toBeat(self, t)
    local c = findCurve(self, inst, name, beat, beat)
    if not c then return nil end
    local phase = (beat - c.t0) / c.duration
    if phase < 0 then phase = 0 elseif phase > 1 then phase = 1 end
    return c.lk:at(phase).y
end

--- EXACT slice of the expression BPF over score seconds [t0, t1]: the
--- endpoints plus every knot strictly inside, at their true phases. Flat
--- within epsilon -> a scalar param. Returns the param and a one-line trace
--- of what it holds.
---@param inst string
---@param t0 number score seconds
---@param t1 number score seconds
---@return table sc_lib.phrase, string trace
function SvgScore:sliceExpression(inst, t0, t1)
    assertResolved(self, "sliceExpression")
    local bt0, bt1 = toBeat(self, t0), toBeat(self, t1)
    local e = self.expr[inst]
    local xs, ys = {}, {}
    local span = (bt1 > bt0) and (bt1 - bt0) or 0

    local function push(t, y)
        xs[#xs + 1] = (span > 0) and ((t - bt0) / span) or 0
        ys[#ys + 1] = y
    end

    push(bt0, expressionAtBeat(self, inst, bt0))
    if e and span > 0 then
        local knots = {}
        for _, b in ipairs(e.breakpoints) do
            if b.t > bt0 + EPS and b.t < bt1 - EPS then knots[#knots + 1] = b.t end
        end
        for _, r in ipairs(e.ramps) do
            if r.t0 > bt0 + EPS and r.t0 < bt1 - EPS then knots[#knots + 1] = r.t0 end
            if r.t1 > bt0 + EPS and r.t1 < bt1 - EPS then knots[#knots + 1] = r.t1 end
        end
        table.sort(knots)
        local last
        for _, t in ipairs(knots) do
            if last == nil or (t - last) > EPS then
                -- A dynamic STEPS: where the level just before the knot
                -- differs from the level at it, both go in, so the step
                -- stays a step rather than a ramp from the previous knot.
                local before, at = expressionAtBeat(self, inst, t - STEP), expressionAtBeat(self, inst, t)
                if math.abs(at - before) > 1e-6 then push(t - STEP, before) end
                push(t, at)
                last = t
            end
        end
    end
    -- The end reads the level just BEFORE bt1: a dynamic placed exactly
    -- where this note ends (the next event's level) is a step at bt1, and
    -- reading it here turned a fade to niente into a ramp back up to it.
    push(bt1, expressionAtBeat(self, inst, (span > 0) and (bt1 - STEP) or bt1))

    local ymin, ymax = ys[1], ys[1]
    for _, y in ipairs(ys) do
        if y < ymin then ymin = y end
        if y > ymax then ymax = y end
    end
    if (ymax - ymin) < 1e-6 then
        return sc_lib.phrase(ys[1]), ("expr %.2f (flat)"):format(ys[1])
    end
    return sc_lib.phrase({ x = xs, y = ys }),
           ("expr %.2f..%.2f (%d pts)"):format(ymin, ymax, #ys)
end

--- The phase window of curve `name` that the note span [t0, t1] (score
--- seconds) covers, as a bezier phrase over the curve's server buffer.
--- Curves continuing across system breaks are one line, so the window is
--- over the whole line. p0/p1 are NOT clamped: past 0..1 the server's loop-0
--- clamp holds the edge value. Returns nil when no line overlaps the span.
---@param inst string
---@param name string  the curve's exported name
---@param t0 number score seconds
---@param t1 number score seconds
---@return table|nil sc_lib.phrase, string|nil trace
function SvgScore:curveWindow(inst, name, t0, t1)
    local bt0, bt1 = toBeat(self, t0), toBeat(self, t1)
    local ln = pickInstance(self.contextLines[inst] and self.contextLines[inst][name], bt0, bt1)
        or pickInstance(self.standaloneLines[inst] and self.standaloneLines[inst][name], bt0, bt1)
    if not ln then return nil end
    local p0, p1 = (bt0 - ln.t0) / ln.duration, (bt1 - ln.t0) / ln.duration
    return sc_lib.phrase{ bezier = ln.buffer, window = { p0, p1 } },
           ("curve %s %s [%.3f..%.3f]"):format(name, ln.buffer, p0, p1)
end

--- Piecewise-linear read of a `{ x =, y = }` ladder at `x`, clamped at
--- both ends.
local function lerpLadder(ladder, x)
    local xs, ys = ladder.x, ladder.y
    if x <= xs[1] then return ys[1] end
    if x >= xs[#xs] then return ys[#ys] end
    for i = 1, #xs - 1 do
        if x <= xs[i + 1] then
            local f = (x - xs[i]) / (xs[i + 1] - xs[i])
            return ys[i] + (ys[i + 1] - ys[i]) * f
        end
    end
    return ys[#ys]
end

--- A note's pitch over its own span as a param: flat `midi` for an
--- ordinary note; for a note carrying a `gliss` (a Lookup in staff steps
--- from the head, phase 0..1 over the note, with its `semitones` ladder),
--- SAMPLED at `samples` intervals, each sample's steps taken through the
--- ladder to semitones from `midi`. A gliss on an unpitched note (no
--- ladder) is a duration only and reads flat.
---@param m table note member
---@param samples number|nil  intervals sampled (default 16)
---@return table sc_lib.phrase, string trace
function SvgScore.pitchOf(m, samples)
    local g = m.gliss
    if not g or not g.semitones or m.midi == nil then
        return sc_lib.phrase(m.midi), ("pitch %s (flat)"):format(tostring(m.midi))
    end
    samples = samples or 16
    local lk = Lookup:new(g)
    local xs, ys = {}, {}
    for i = 0, samples do
        local phase = i / samples
        xs[#xs + 1] = phase
        ys[#ys + 1] = m.midi + lerpLadder(g.semitones, lk:at(phase).y)
    end
    return sc_lib.phrase({ x = xs, y = ys }),
           ("pitch gliss %.2f..%.2f (sampled %d)"):format(ys[1], ys[#ys], #ys)
end

--- The authored marks and hairpins over score seconds [t0, t1], symbolic:
--- `{ t =, value = }` for a mark, `{ t0 =, t1 =, from =, to = }` for a
--- hairpin (t1 the resolved endTime/toTime) -- times in score seconds, a
--- flat list sorted by time.
---@param inst string
---@param t0 number score seconds
---@param t1 number score seconds
---@return table
function SvgScore:dynamics(inst, t0, t1)
    local bt0, bt1 = toBeat(self, t0), toBeat(self, t1)
    local out = {}
    local e = self.expr[inst]
    if not e then return out end
    for _, b in ipairs(e.breakpoints) do
        if b.value ~= nil and b.t >= bt0 - EPS and b.t <= bt1 + EPS then
            out[#out + 1] = { t = b.t * 60 / self.bpm, value = b.value }
        end
    end
    for _, r in ipairs(e.ramps) do
        if r.t1 >= bt0 - EPS and r.t0 <= bt1 + EPS then
            out[#out + 1] = { t0 = r.t0 * 60 / self.bpm, t1 = r.t1 * 60 / self.bpm, from = r.from, to = r.to }
        end
    end
    table.sort(out, function(a, b) return (a.t or a.t0) < (b.t or b.t0) end)
    return out
end

-- ---------------------------------------------------------------------------
-- The only default handler: releases a persistent voice whose key is still
-- registered. A note that ended itself has had its key reclaimed on /n_end
-- and is left alone; a transient voice never carries a key at all.
-- ---------------------------------------------------------------------------

--- The default `off`: releases a persistent voice by `r.key`, if any and
--- still registered. An instrument overrides `off` for a tail
--- (`sc_lib.release`, a fade) when a hard free is wrong for it.
function SvgScore.defaultOff(v, r, tick)
    if not r or not r.key then return end
    local id = sc:persistentID(r.key, false)
    if id and id >= 0 then sc_lib.kill(tick.output, r.key) end
end

-- ---------------------------------------------------------------------------
-- The player
-- ---------------------------------------------------------------------------

local Player = {}
Player.__index = Player

--- Builds a player over this score.
---@param opts table
---   orch          table   instrument -> { dyn=, on=, hold=?, off=? } (required)
---   trace         bool    print one line per onset naming each fact's source
---   curveSamples  number  intervals per sampled gliss slice (16)
---   catchUp       bool    fire spans the playhead has already passed (false)
---   loop          bool    loop the cursor (false)
---@return table Player
function SvgScore:player(opts)
    opts = opts or {}
    if opts.orch == nil then error("[SvgScore] player needs `orch`", 2) end
    for name, entry in pairs(opts.orch) do
        if type(entry.dyn) ~= "table" then
            error(("[SvgScore] instrument '%s' needs a `dyn` table"):format(name), 2)
        end
        if type(entry.on) ~= "function" then
            error(("[SvgScore] instrument '%s' needs an `on` handler"):format(name), 2)
        end
    end
    self:resolve(opts.orch)

    local seq = Sequencer:new():from_array(self.stream, "time")
    local p = setmetatable({
        score = self,
        orch = opts.orch,
        trace = opts.trace or false,
        curveSamples = opts.curveSamples or 16,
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
        say(("%s: %d events, %d members, %.3f beats @ %g bpm = %.1fs; catchUp=%s loop=%s"):format(
            self.name or "score", #seq.sortedTimes, #p.voices.spans, seq:duration(), self.bpm,
            seq:duration() * 60 / self.bpm, tostring(opts.catchUp or false), tostring(opts.loop or false)))
        for inst, byName in pairs(self.contextCurves) do
            for name in pairs(byName) do say(("context curve    %-4s %s"):format(inst, name)) end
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

--- Resolves a member at its onset into `r` (docs/score-to-sound.md §1.3).
--- Only a note or a standalone curve, on an instrument with an ORCH entry,
--- produces one; everything else (a dynamic, hairpin, slur, rest, context
--- curve, xy curve, or an instrument with no entry) returns nil.
function Player:resolve(v)
    local m = v.member
    local score = self.score
    local inst = m.instrument
    local o = self.orch[inst]
    if not o then return nil end

    local trace = {}
    local role
    if m.type == "note" then
        role = "note"
    elseif m.type == "curve" then
        local mode = m.lookup and m.lookup.path_mode
        if mode == "xy" then return nil end
        if score.notesByInstrument[inst] then return nil end -- context curve: consumed by its notes
        role = "standalone"
    else
        return nil
    end

    local t0s, t1s = v.t0 * 60 / score.bpm, v.t1 * 60 / score.bpm
    local r = { inst = inst, orch = o, member = m, role = role, midi = m.midi,
                dur = v.dur * 60 / score.bpm, score = score, trace = trace }

    if role == "note" and m.midi == nil then
        warnOnce(self, "nomidi:" .. inst, ("%s has notes without midi"):format(inst))
    end

    local expr, how = score:sliceExpression(inst, t0s, t1s)
    r.expr = expr
    trace[#trace + 1] = "expr <- " .. how:gsub("^expr%s+", "")

    if role == "note" then
        local pitch, howP = SvgScore.pitchOf(m, self.curveSamples)
        r.pitch = pitch
        if m.gliss then trace[#trace + 1] = "pitch <- " .. howP:gsub("^pitch%s+", "") end
    end

    r.dynamics = score:dynamics(inst, t0s, t1s)

    r.curves = {}
    local curveTrace = {}
    if role == "note" then
        for name in pairs(score.contextCurves[inst] or {}) do
            local p, how2 = score:curveWindow(inst, name, t0s, t1s)
            if p then
                r.curves[name] = p
                curveTrace[#curveTrace + 1] = how2:match("^curve%s+(.*)$")
            end
        end
    else -- standalone curve
        local p, how2 = score:curveWindow(inst, m.name, t0s, t1s)
        if p then
            r.curves[m.name] = p
            curveTrace[#curveTrace + 1] = how2:match("^curve%s+(.*)$")
        end
    end
    if #curveTrace > 0 then
        trace[#trace + 1] = "curves: " .. table.concat(curveTrace, ", ")
    end

    -- A `hold` on the entry is the persistence switch.
    if o.hold ~= nil then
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
        head = ("on   %-4s curve %-10s dur=%.3fs"):format(r.inst, tostring(m.name), r.dur)
    end
    if r.key then head = head .. "  key=" .. r.key end
    say(head .. "  " .. table.concat(r.trace, "  "))
end

--- One tick: mirrors cue.update argument for argument. Builds the `tick`
--- table once, converts scoreTime to a beat, asks Voices, resolves each
--- onset, dispatches on/hold/off through the member's instrument.
---@param event any  the cue's `event` argument, passed through to handlers in `tick`
---@param analysis any  the cue's `analysis` argument, passed through to handlers in `tick`
---@param output userdata|nil the MapOSC bundle
---@param state any  the cue's `state` argument, passed through to handlers in `tick`
---@param scoreTime number seconds -- whatever the cue passes; not necessarily cueTime
---@param pieceTime number  seconds since app start, as the cue passes it
---@param source string
function Player:tick(event, analysis, output, state, scoreTime, pieceTime, source)
    local tick = { event = event, analysis = analysis, output = output, state = state,
                   scoreTime = scoreTime, pieceTime = pieceTime, source = source }
    local beat = scoreTime * self.score.bpm / 60
    for _, v in ipairs(self.voices:at(beat)) do
        if v.state == 1 then
            local r = self:resolve(v)
            if r then
                v.data.r = r
                if self.trace then traceLine(v, r) end
                r.orch.on(v, r, tick)
            end
        elseif v.state == 0 then
            local r = v.data.r
            if r and r.orch.hold then r.orch.hold(v, r, tick) end
        else -- -1
            local r = v.data.r
            if r then (r.orch.off or SvgScore.defaultOff)(v, r, tick) end
        end
    end
end

--- Ends every sounding voice through the same off dispatch, with
--- `tick = { output = output, source = "stop" }`.
---@param output userdata|nil  the MapOSC bundle the off messages are added to
function Player:stop(output)
    local tick = { output = output, source = "stop" }
    for _, v in ipairs(self.voices:allOff()) do
        local r = v.data.r
        if r then (r.orch.off or SvgScore.defaultOff)(v, r, tick) end
    end
end

return SvgScore
