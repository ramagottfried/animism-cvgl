-- File: lua-lib/lib/SvgScore.lua
--
-- From a drawn score (an svg-parse-to-data export) to synth parameters.
-- The layer between lib/Tracker.lua and lib/sc.lua: the Tracker says which events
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
--   A ramp ends at the drawn tip (its `_dur` past the entry); a WRITTEN hairpin (cresc. as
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
--   A `curve` event on a voice that also has notes is CONTEXT for them: its
--   window over each note's span is `r.curves.<name>` -- which synth arg that
--   drives, and at what range, is the instrument's line, not the library's. A
--   curve on a voice with NO notes is a sound of its own, spawned over the
--   stave's span, role "standalone" (`SvgScore:curveRole(inst)` says which).
--   `xy` curves have no readout yet and are skipped in both roles, loudly.
--
-- SLICING
--
--   The expression BPF is linear, so a note's slice is exact: its two
--   endpoints plus every knot strictly inside. A slice that is flat within
--   epsilon becomes a scalar param. A drawn curve is not sliced: `curveWindow`
--   names its server Bezier buffer (`lookup.buffer`) and the phase window the
--   note covers. `curveSamples` (default 16) is the number of intervals
--   sampled for a gliss.
--
-- HANDLERS
--
--   Every ORCH entry is a plain instrument definition: `dyn` (required),
--   `on` (required), `hold`/`off` (optional). `on`/`hold`/`off` all take
--   `(v, r, tick)` -- `v` the Tracker event, `r` what the player resolved at
--   the event's onset (`inst`, `orch`, `event`, `role`, `midi`, `pitch`,
--   `dur` seconds, `expr`, `dynamics`, `curves`, `key`, `score`, `trace`), `tick`
--   the cue's own `update` arguments by name plus `scoreTime`. A `hold` on
--   the entry is what makes that instrument's voices PERSISTENT: the player
--   spawns with a filled `r.key`, so `hold` can set against it.
--   `SvgScore.defaultOff` -- releases a persistent voice still registered --
--   is the only default, used when the entry has no `off` of its own.
--
--   `dynamic`, `hairpin`, `slur`, `rest` and a context `curve` never reach an
--   instrument; they are consumed at load or carry no sound of their own.
--
-- TRACE (`trace = true`)
--
--   One line per `on` and per `off` (including `player:stop`), never `hold`:
--     <score time> on  <inst> note midi=64 dur=0.500s key=.. | expr .. | pitch .. | <curve> ..
--     <score time> off <inst> note midi=64 key=..
--   `r.trace` is `{ expr = desc, pitch = desc|nil (a gliss only), curves = { [name] = desc } }`.

local Sequence  = require("lib.Sequence")
local Lookup    = require("lib.Lookup")
local SvgModules = require("lib.SvgModules")
local sc_lib    = require("lib.sc")

local SvgScore = {}
SvgScore.__index = SvgScore

local EPS = 1e-9
local STEP = 1e-6 -- beats: how far before a knot the pre-step level is read

-- printc is an engine global; headless runs (drive.lua, the luajit test)
-- may not define it.
local function log(color, msg)
    local pc = rawget(_G, "printc")
    if pc then pc(color, "[SvgScore] " .. msg) else print("[SvgScore] " .. msg) end
end

local function lerp(a, b, t) return a + (b - a) * t end

-- ---------------------------------------------------------------------------
-- Construction
-- ---------------------------------------------------------------------------

--- Wraps an already-loaded stream. `info.bpm` (or `info.tempo.bpm`, the
--- shape of the score file's `info`) is the page tempo. `orch` is given
--- through :player{} or :resolve().
---@param stream table the flat time-ordered export
---@param info table { bpm = }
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
        -- curves[inst][name] = lines by t0. A line is every stave entry sharing one
        -- server buffer: { buffer=, t0=, duration=, entries = { {t0=, duration=, lookup=, lk=?}, ... } }.
        -- `lk` is the entry's Lookup, built on first read by :curve().
        curves = {},
        notesByInstrument = {},
        instruments = {},      -- every instrument that appears, in first-seen order
        orch = nil,
        defaultLevel = {},     -- [inst] = dyn.mf
        resolved = false,
    }, SvgScore)
    self:scan()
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
---@param info? table { score = module name, bpm = }; a stated bpm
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
-- The scan: two passes over the RAW stream (not the Tracker, which only exposes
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
    -- Pass A: which instruments carry notes at all (:curveRole reads it).
    for _, group in ipairs(self.stream) do
        for _, ev in ipairs(group._events) do
            seen(self, ev.instrument)
            if ev.type == "note" then self.notesByInstrument[ev.instrument] = true end
        end
    end

    local raw = {} -- [inst][name] = { { t0=, duration=, lookup=, buffer= }, ... }

    -- Pass B: expression breakpoints and ramps (values still the authored
    -- strings; :resolve() maps them through each instrument's dyn), and
    -- the curve staves.
    for _, group in ipairs(self.stream) do
        local t = group.time
        for _, ev in ipairs(group._events) do
            if ev.type == "dynamic" then
                local e = ensureExpr(self, ev.instrument)
                e.breakpoints[#e.breakpoints + 1] = { t = t, value = ev.value }
            elseif ev.type == "hairpin" then
                -- The drawn tip is the arrival; a written hairpin has none and
                -- ends at its `toTime`, the only end the marking has.
                local t1 = ev._dur and (t + ev._dur) or ev.toTime
                if t1 == nil then
                    log("yellow", ("hairpin on %s at %.3f has neither _dur nor toTime -- ignored"):format(
                        tostring(ev.instrument), t))
                else
                    local e = ensureExpr(self, ev.instrument)
                    e.ramps[#e.ramps + 1] = { t0 = t, t1 = t1, from = ev.from, to = ev.to }
                end
            elseif ev.type == "curve" then
                local mode = ev.lookup and ev.lookup.path_mode
                if mode == "xy" then
                    log("yellow", ("curve %s %s at %.3f is xy -- skipped, no 2D readout yet"):format(
                        tostring(ev.instrument), tostring(ev.name), t))
                else
                    local buffer = ev.lookup and ev.lookup.buffer
                    if buffer == nil then
                        error(("[SvgScore] curve %s on %s (stave at %.3f) has no lookup.buffer -- "
                               .. "stale export; re-export with svg-parse-to-data (export_all)"):format(
                            tostring(ev.name), tostring(ev.instrument), t), 0)
                    end
                    -- A LIST per name, not one entry: a multi-page score draws
                    -- the same stave (`breath`, `env`) once per page, and the
                    -- last one overwriting the rest read page 1 as "off the
                    -- stave" -> nil. Which instance a reading takes is
                    -- decided by time.
                    raw[ev.instrument] = raw[ev.instrument] or {}
                    local list = raw[ev.instrument][ev.name] or {}
                    list[#list + 1] = { t0 = t, duration = ev._dur or 0, lookup = ev.lookup,
                                        buffer = buffer }
                    raw[ev.instrument][ev.name] = list
                end
            end
        end
    end

    for _, e in pairs(self.expr) do
        table.sort(e.breakpoints, function(a, b) return a.t < b.t end)
        table.sort(e.ramps, function(a, b) return a.t0 < b.t0 end)
    end
    -- A line is every stave entry sharing one server buffer: a curve that
    -- continues across a system break is one Bezier packing, so one window.
    for inst, byName in pairs(raw) do
        self.curves[inst] = {}
        for name, list in pairs(byName) do
            table.sort(list, function(a, b) return a.t0 < b.t0 end)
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
                ln.entries[#ln.entries + 1] = { t0 = e.t0, duration = e.duration, lookup = e.lookup }
            end
            table.sort(lines, function(a, b) return a.t0 < b.t0 end)
            self.curves[inst][name] = lines
        end
    end
end

--- Whether the curves of `inst` are context for its notes or a sound of their own.
---@param inst string
---@return "context"|"standalone"
function SvgScore:curveRole(inst)
    return self.notesByInstrument[inst] and "context" or "standalone"
end

--- The HOLD reading: the last breakpoint at or before beat t, ramps ignored,
--- else dyn.mf (0.5 with no orch entry). A ramp's missing endpoint falls back
--- to this; using the full level there would have the endpoint depend on itself.
local function heldLevel(self, inst, bps, t)
    local y
    for _, b in ipairs(bps) do
        if b.t <= t + EPS then if b.y ~= nil then y = b.y end else break end
    end
    return y or self.defaultLevel[inst] or 0.5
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

    -- An instrument with no orch entry keeps y = nil on its breakpoints, and
    -- every reader falls back to 0.5.
    for inst, e in pairs(self.expr) do
        local dyn = orch[inst] and orch[inst].dyn
        if dyn ~= nil then
            if dyn.mf == nil then
                log("yellow", ("%s: dyn has no `mf`; a note under nothing authored reads 0.5"):format(inst))
            end
            self.defaultLevel[inst] = dyn.mf or 0.5

            -- Drop the arrival breakpoints of a previous resolve, keep the authored ones.
            local authored = {}
            for _, b in ipairs(e.breakpoints) do
                if b.value ~= nil then
                    b.y = dyn[b.value]
                    if b.y == nil then
                        log("yellow", ("dynamic '%s' (%s at %.3f) not in dyn -- ignored"):format(
                            tostring(b.value), inst, b.t))
                    end
                    authored[#authored + 1] = b -- a nil y is skipped by every reader
                end
            end
            for _, r in ipairs(e.ramps) do
                r.y0 = (r.from and dyn[r.from]) or heldLevel(self, inst, authored, r.t0)
                r.y1 = (r.to and dyn[r.to]) or heldLevel(self, inst, authored, r.t1)
                if r.from and dyn[r.from] == nil then
                    log("yellow", ("hairpin from '%s' (%s at %.3f) not in dyn -- using the held level"):format(
                        r.from, inst, r.t0))
                end
                if r.to and dyn[r.to] == nil then
                    log("yellow", ("hairpin to '%s' (%s at %.3f) not in dyn -- using the held level"):format(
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
local function toSec(self, beat) return beat * 60 / self.bpm end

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
    return heldLevel(self, inst, e.breakpoints, t)
end

--- The expression level of `inst` at score second `t`.
---@param inst string
---@param t number score seconds
---@return number
function SvgScore:expression(inst, t)
    assertResolved(self, "expression")
    return expressionAtBeat(self, inst, toBeat(self, t))
end

--- The line of `lines` (sorted by t0) overlapping beats [bt0, bt1] (a point
--- when bt1 == bt0), or nil. Where two overlap the earlier one is read.
local function pickInstance(list, bt0, bt1)
    if not list then return nil end
    for _, c in ipairs(list) do
        if c.duration > 0 and bt1 >= c.t0 - EPS and bt0 <= c.t0 + c.duration + EPS then
            return c
        end
    end
    return nil
end

--- The entry (stave) of curve `name` on `inst` covering beat `bt`, or nil.
--- Where two overlap the earlier one is read.
local function findEntry(self, inst, name, bt)
    local lines = self.curves[inst] and self.curves[inst][name]
    local best
    for _, ln in ipairs(lines or {}) do
        for _, e in ipairs(ln.entries) do
            if e.duration > 0 and bt >= e.t0 - EPS and bt <= e.t0 + e.duration + EPS
                and (best == nil or e.t0 < best.t0) then
                best = e
            end
        end
    end
    return best
end

--- The drawn curve `name` on `inst` read at score second `t`, or nil outside
--- its stave (no clamped edge value pretending to be a reading). Reads the
--- stave covering `t`, at the phase within that stave; its Lookup is built on
--- first read.
---@param inst string
---@param name string the curve's exported name
---@param t number score seconds
---@return number|nil
function SvgScore:curve(inst, name, t)
    local beat = toBeat(self, t)
    local e = findEntry(self, inst, name, beat)
    if not e then return nil end
    local phase = (beat - e.t0) / e.duration
    if phase < 0 then phase = 0 elseif phase > 1 then phase = 1 end
    e.lk = e.lk or Lookup:new(e.lookup)
    return e.lk:at(phase).y
end

--- EXACT slice of the expression BPF over score seconds [t0, t1]: the
--- endpoints plus every knot strictly inside, at their true phases. Flat
--- within epsilon -> a scalar param. Returns the param and a short
--- description of what it holds.
---@param inst string
---@param t0 number score seconds
---@param t1 number score seconds
---@return table sc_lib.phrase, string desc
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
        return sc_lib.phrase(ys[1]), ("%.2f (flat)"):format(ys[1])
    end
    return sc_lib.phrase({ x = xs, y = ys }),
           ("%.2f..%.2f (%d pts)"):format(ymin, ymax, #ys)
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
---@return table|nil sc_lib.phrase, string|nil desc
function SvgScore:curveWindow(inst, name, t0, t1)
    local bt0, bt1 = toBeat(self, t0), toBeat(self, t1)
    local ln = pickInstance(self.curves[inst] and self.curves[inst][name], bt0, bt1)
    if not ln then return nil end
    local p0, p1 = (bt0 - ln.t0) / ln.duration, (bt1 - ln.t0) / ln.duration
    return sc_lib.phrase{ bezier = ln.buffer, window = { p0, p1 } },
           ("%s [%.3f..%.3f]"):format(ln.buffer, p0, p1)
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
---@param ev table note event
---@param samples number|nil  intervals sampled (default 16)
---@return table sc_lib.phrase, string desc
function SvgScore.pitchOf(ev, samples)
    local g = ev.gliss
    if not g or not g.semitones or ev.midi == nil then
        return sc_lib.phrase(ev.midi), ("%s (flat)"):format(tostring(ev.midi))
    end
    samples = samples or 16
    local lk = Lookup:new(g)
    local xs, ys = {}, {}
    for i = 0, samples do
        local phase = i / samples
        xs[#xs + 1] = phase
        ys[#ys + 1] = ev.midi + lerpLadder(g.semitones, lk:at(phase).y)
    end
    return sc_lib.phrase({ x = xs, y = ys }),
           ("gliss %.2f..%.2f (%d pts)"):format(ys[1], ys[#ys], #ys)
end

--- The authored marks and hairpins over score seconds [t0, t1], symbolic:
--- `{ t =, value = }` for a mark, `{ t0 =, t1 =, from =, to = }` for a
--- hairpin (t1 the resolved end (t + _dur, or toTime)) -- times in score seconds, a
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
            out[#out + 1] = { t = toSec(self, b.t), value = b.value }
        end
    end
    for _, r in ipairs(e.ramps) do
        if r.t1 >= bt0 - EPS and r.t0 <= bt1 + EPS then
            out[#out + 1] = { t0 = toSec(self, r.t0), t1 = toSec(self, r.t1), from = r.from, to = r.to }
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

--- Tracker span rule: a member's own `_dur`, else a point. Not the Tracker's
--- default, which lends a member the segment's `_dur`: the final entry's `_dur`
--- (time to the end) would stretch its dynamics and hairpin points to the end.
local function eventSpan(event, t0)
    return t0, t0 + (event._dur or 0)
end

--- Builds a player over this score.
---@param opts table
---   orch          table   instrument -> { dyn=, on=, hold=?, off=? } (required)
---   trace         bool    print a line per on and per off (see TRACE in the header)
---   curveSamples  number  intervals per sampled gliss slice (16)
---   catchUp       bool    fire spans the playhead has already passed (false)
---   loop          bool    loop the tracker (false)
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

    local seq = Sequence.times(SvgModules.toTimes(self.stream))
    local p = setmetatable({
        score = self,
        orch = opts.orch,
        trace = opts.trace or false,
        curveSamples = opts.curveSamples or 16,
        seq = seq,
        tracker = seq:tracker{
            catchUp = opts.catchUp or false,
            loop    = opts.loop or false,
            span    = eventSpan,
        },
        nextKey = 0,
        lastTime = nil, -- score time of the last tick, for the trace line of :stop
        warned = {},
    }, Player)

    -- Every instrument that will spawn needs an ORCH entry; say so once, up
    -- front, rather than once per note.
    for _, inst in ipairs(self.instruments) do
        local sounds = self.notesByInstrument[inst] or self.curves[inst]
        if sounds and not p.orch[inst] then
            log("yellow", ("no ORCH entry for '%s' -- its notes/curves will not spawn"):format(inst))
        end
    end
    if p.trace then
        log("cyan", ("%s: %d onsets, %d events, %.3f beats @ %g bpm = %.1fs; catchUp=%s loop=%s"):format(
            self.name or "score", #seq.sortedTimes, #p.tracker.entries, seq:duration(), self.bpm,
            toSec(self, seq:duration()), tostring(opts.catchUp or false), tostring(opts.loop or false)))
        for inst, byName in pairs(self.curves) do
            for name in pairs(byName) do
                log("cyan", ("%-10s curve %-4s %s"):format(self:curveRole(inst), inst, name))
            end
        end
    end
    return p
end

local function warnOnce(p, key, msg)
    if p.warned[key] then return end
    p.warned[key] = true
    log("yellow", msg)
end

--- Resolves an event at its onset into `r` (docs/score-to-sound.md §1.3).
--- Only a note or a standalone curve, on an instrument with an ORCH entry,
--- produces one; everything else (a dynamic, hairpin, slur, rest, context
--- curve, xy curve, or an instrument with no entry) returns nil.
function Player:onset(v)
    local ev = v.data
    local score = self.score
    local inst = ev.instrument
    local o = self.orch[inst]
    if not o then return nil end

    local trace = { curves = {} }
    local role
    if ev.type == "note" then
        role = "note"
    elseif ev.type == "curve" then
        local mode = ev.lookup and ev.lookup.path_mode
        if mode == "xy" then return nil end
        if score:curveRole(inst) == "context" then return nil end -- consumed by its notes
        role = "standalone"
    else
        return nil
    end

    local t0s, t1s = toSec(score, v.t0), toSec(score, v.t1)
    local r = { inst = inst, orch = o, event = ev, role = role, midi = ev.midi,
                dur = toSec(score, v.dur), score = score, trace = trace }

    if role == "note" and ev.midi == nil then
        warnOnce(self, "nomidi:" .. inst, ("%s has notes without midi"):format(inst))
    end

    r.expr, trace.expr = score:sliceExpression(inst, t0s, t1s)

    if role == "note" then
        local pitch, desc = SvgScore.pitchOf(ev, self.curveSamples)
        r.pitch = pitch
        if ev.gliss then trace.pitch = desc end
    end

    r.dynamics = score:dynamics(inst, t0s, t1s)

    r.curves = {}
    local names = {}
    if role == "note" then
        for name in pairs(score.curves[inst] or {}) do names[#names + 1] = name end
    else -- standalone curve
        names[1] = ev.name
    end
    for _, name in ipairs(names) do
        local p, desc = score:curveWindow(inst, name, t0s, t1s)
        if p then
            r.curves[name] = p
            trace.curves[name] = desc
        end
    end

    -- A `hold` on the entry is the persistence switch.
    if o.hold ~= nil then
        self.nextKey = self.nextKey + 1
        r.key = ("%s.%s.%d"):format(inst, ev.type, self.nextKey)
    end
    return r
end

--- One trace line for a voice's `on` (with where each fact came from) or `off`.
local function traceLine(on, scoreTime, r)
    local ev = r.event
    local what = (ev.type == "note") and ("note midi=" .. tostring(ev.midi))
                                      or ("curve " .. tostring(ev.name))
    local line = ("%7.3fs %s %-4s %s"):format(scoreTime, on and "on  " or "off ", r.inst, what)
    if on then line = line .. ("  dur=%.3fs"):format(r.dur) end
    if r.key then line = line .. "  key=" .. r.key end
    if on then
        local t = r.trace
        line = line .. "  | expr " .. t.expr
        if t.pitch then line = line .. "  | pitch " .. t.pitch end
        local names = {}
        for name in pairs(t.curves) do names[#names + 1] = name end
        table.sort(names)
        for _, name in ipairs(names) do line = line .. "  | " .. name .. " " .. t.curves[name] end
    end
    log("cyan", line)
end

--- One tick: mirrors cue.update argument for argument. Builds the `tick`
--- table once, converts scoreTime to a beat, asks the Tracker, resolves each
--- onset, dispatches on/hold/off through the event's instrument.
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
    self.lastTime = scoreTime
    local beat = toBeat(self.score, scoreTime)
    for _, v in ipairs(self.tracker:at(beat)) do
        if v.state == 1 then
            local r = self:onset(v)
            if r then
                v.stash.r = r
                if self.trace then traceLine(true, scoreTime, r) end
                r.orch.on(v, r, tick)
            end
        elseif v.state == 0 then
            local r = v.stash.r
            if r and r.orch.hold then r.orch.hold(v, r, tick) end
        else -- -1
            local r = v.stash.r
            if r then
                if self.trace then traceLine(false, scoreTime, r) end
                (r.orch.off or SvgScore.defaultOff)(v, r, tick)
            end
        end
    end
end

--- Ends every sounding voice through the same off dispatch, with
--- `tick = { output = output, source = "stop" }`.
---@param output userdata|nil  the MapOSC bundle the off messages are added to
function Player:stop(output)
    local tick = { output = output, source = "stop" }
    for _, v in ipairs(self.tracker:allOff()) do
        local r = v.stash.r
        if r then
            if self.trace then traceLine(false, self.lastTime or 0, r) end
            (r.orch.off or SvgScore.defaultOff)(v, r, tick)
        end
    end
end

return SvgScore
