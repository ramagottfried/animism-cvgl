-- File: lua-lib/lib/SvgModules.lua
--
-- Reading the `modules` of an svg-parse-to-data export: snippets drawn in
-- Illustrator outside any system (a `<name>-stave` or `<name>-frame` group),
-- for a cue to take apart and recombine -- a rhythm from one stave, pitches
-- from another, one measure looped. Data only: nothing here spawns or plays.
-- lib/SvgScore.lua is the other reader, for a whole score's sequence.
--
--   local SvgModules = require("lib.SvgModules")
--   local score   = SvgModules.load("env-library")           -- re-required each call
--   local rhythm  = SvgModules.get(score, "rhythm-pattern", 1, 2) -- module 1, measure 2
--   local seq     = SvgModules.sequence(rhythm)               -- loops at the barline
--   local pitches = SvgModules.cycle(SvgModules.pitchSlots(SvgModules.get(score, "pattern")))
--
-- THE SHAPE (svg-parse-to-data REFERENCE.md, "modules")
--
--   score.modules[name]            every module so tagged, in reading order
--   score.modules[name][i]         a stream: { {time, _events = {members}}, ... },
--                                  times in beats on its own clock from 0; the
--                                  final entry also has _dur (time to the end);
--                                  a member's own length is its _dur (a point has
--                                  none); named keys
--                                  after the list part: id, duration,
--                                  tempo ({bpm, ...} or nil), measures, extent
--   score.modules[name][i].measures[n]  the same stream shape on ITS OWN clock
--                                  from 0, plus time/duration (its place on the
--                                  module's clock) and tempo (in force at its start)
--
-- `ipairs` over a stream walks the onsets and never sees the named keys.

local Sequence = require("lib.Sequence")

local M = {}

--- Requires an export fresh, so a cue reload picks up a re-export.
---@param name string the exported .lua's module name, without ".lua"
---@return table score
function M.load(name)
    package.loaded[name] = nil
    return require(name)
end

--- A module (`measure` nil) or one of its measures, with errors that name
--- what is there instead.
---@param score table a loaded export
---@param name string the group tag without its -stave/-frame suffix
---@param instance? integer which one in reading order, default 1
---@param measure? integer
---@return table stream
function M.get(score, name, instance, measure)
    instance = instance or 1
    local list = score.modules and score.modules[name]
    if not list then
        local names = {}
        for k in pairs(score.modules or {}) do names[#names + 1] = k end
        table.sort(names)
        error(("[SvgModules] no module %q; there are: %s"):format(name, table.concat(names, ", ")), 2)
    end
    local mod = list[instance]
    if not mod then
        error(("[SvgModules] %s has %d instance(s), not %d"):format(name, #list, instance), 2)
    end
    if measure == nil then return mod end
    local m = mod.measures and mod.measures[measure]
    if not m then
        error(("[SvgModules] %s[%d] has %d measure(s), not %d")
            :format(name, instance, mod.measures and #mod.measures or 0, measure), 2)
    end
    return m
end

--- The tempo for a stream: its own, then each fallback in turn (a module, a
--- number). A measure's `tempo` is the one in force at its start.
---@param stream table
---@param ... table|number fallbacks: streams with a `tempo`, or a bpm
---@return number|nil bpm
function M.bpm(stream, ...)
    if stream.tempo and stream.tempo.bpm then return stream.tempo.bpm end
    for i = 1, select("#", ...) do
        local f = select(i, ...)
        if type(f) == "number" then return f end
        if type(f) == "table" and f.tempo and f.tempo.bpm then return f.tempo.bpm end
    end
    return nil
end

--- A stream's onsets as an array whose last event carries a `_dur` reaching
--- `stream.duration`, so a Sequence built from it lasts to the barline, not
--- to the last onset -- loops and concats keep a trailing rest. Copies: the
--- export is shared by every cue that requires it.
---@param stream table
---@return table[]
function M.loopable(stream)
    local arr = {}
    for i, ev in ipairs(stream) do arr[i] = ev end
    local last = arr[#arr]
    if last and stream.duration then
        local closed = {}
        for k, v in pairs(last) do closed[k] = v end
        closed._dur = stream.duration - last.time
        arr[#arr] = closed
    end
    return arr
end

--- A stream as a table keyed by onset time, for Sequence.times{}. Each entry's
--- fields are kept (`_events`, `_dur`), `time` is dropped (the key carries it). Entries at one time are shallow-merged, later keys winning --
--- so a second entry's `_events` replaces the first's, it does not append.
--- Copies each entry: the export is shared by every cue that requires it.
---@param stream table[]
---@return table<number, table>
function M.toTimes(stream)
    local times = {}
    for _, ev in ipairs(stream) do
        local t = ev.time
        if type(t) == "number" then
            local entry = {}
            for k, v in pairs(ev) do
                if k ~= "time" then entry[k] = v end
            end
            local existing = times[t]
            if existing then
                for k, v in pairs(entry) do existing[k] = v end
            else
                times[t] = entry
            end
        end
    end
    return times
end

--- A Sequence over a stream, lasting to its barline (see loopable).
---@param stream table
---@return Sequence
function M.sequence(stream)
    return Sequence.times(M.toTimes(M.loopable(stream)))
end

--- Several streams end to end, each for its full length.
---@param ... table streams
---@return Sequence
function M.join(...)
    local seqs = {}
    for i = 1, select("#", ...) do seqs[i] = M.sequence((select(i, ...))) end
    return Sequence.concat(unpack(seqs))
end

--- The midi of each pitched note of an onset, in order (a chord has several).
local function pitchedMidis(onset)
    local midis = {}
    for _, ev in ipairs(onset._events) do
        if ev.type == "note" and ev.midi then midis[#midis + 1] = ev.midi end
    end
    return midis
end

--- Pitches in onset order, timing dropped: one slot per onset that has a
--- pitched note, a chord kept as a chord -- { {64}, {71}, {67, 71}, ... }.
---@param stream table
---@return integer[][]
function M.pitchSlots(stream)
    local slots = {}
    for _, onset in ipairs(stream) do
        local chord = pitchedMidis(onset)
        if #chord > 0 then slots[#slots + 1] = chord end
    end
    return slots
end

--- Onsets and pitches as parallel flat lists, e.g. for a server-side phrase:
--- `phase` is 0..1 within the stream, `midi` the first pitched note of each
--- onset's chord. Onsets with no pitched note are skipped, as in pitchSlots.
---@param stream table
---@return number[] phases, integer[] midis
function M.onsets(stream)
    local phases, midis = {}, {}
    for _, onset in ipairs(stream) do
        local chord = pitchedMidis(onset)
        if #chord > 0 then
            phases[#phases + 1] = onset.time / stream.duration
            midis[#midis + 1] = chord[1]
        end
    end
    return phases, midis
end

local Cycle = {}
Cycle.__index = Cycle

--- Steps through a list and wraps, e.g. pitch slots taken one per rhythm
--- onset (talea/color): two cycles of different lengths rotate against each other.
---@param list table non-empty
---@return table cycle  :next() -> item, :reset(), .index (0 before the first next)
function M.cycle(list)
    assert(#list > 0, "[SvgModules] cycle over an empty list")
    return setmetatable({ list = list, index = 0 }, Cycle)
end

function Cycle:next()
    self.index = self.index % #self.list + 1
    return self.list[self.index]
end

function Cycle:reset() self.index = 0 end

local function describeEvent(ev)
    if ev.type == "note" then
        return ("%s(%s) dur %.3f"):format(ev.pitch or "?", tostring(ev.midi), ev._dur or 0)
    end
    return ev.type
end

--- A module's measures and onsets as text lines, for printing from a cue.
---@param mod table a module stream
---@param label? string
---@return string
function M.describe(mod, label)
    local out = {}
    local function bpmOf(s) return s.tempo and s.tempo.bpm or "-" end
    out[1] = ("%s (%s): %d measures, %.3f beats, tempo %s"):format(label or "module",
        tostring(mod.id), mod.measures and #mod.measures or 0, mod.duration or 0, bpmOf(mod))
    for n, m in ipairs(mod.measures or {}) do
        out[#out + 1] = ("  measure %d  at %.3f  length %.3f  tempo %s"):format(n, m.time, m.duration, bpmOf(m))
        for _, onset in ipairs(m) do
            local parts = {}
            for _, ev in ipairs(onset._events) do parts[#parts + 1] = describeEvent(ev) end
            out[#out + 1] = ("    %.3f  %s"):format(onset.time, table.concat(parts, ", "))
        end
    end
    return table.concat(out, "\n")
end

return M
