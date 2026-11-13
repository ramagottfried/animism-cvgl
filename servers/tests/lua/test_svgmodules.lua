-- File: servers/tests/lua/test_svgmodules.lua
--
-- Standalone regression tests for lib.SvgModules: get (+ error messages),
-- bpm fallbacks, loopable (copy, barline-length), sequence/join durations,
-- pitchSlots, onsets, cycle and describe, over an inline fixture shaped like
-- an svg-parse-to-data export. Run it from the repo root:
--
--   luajit servers/tests/lua/test_svgmodules.lua
--
-- No engine globals are needed (the module only requires lib.Sequence).
--
-- Exits non-zero if any assertion fails.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-62s %s  got=%s want=%s",
        name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end

local SvgModules = require("lib.SvgModules")

local function note(midi, pitch, dur) return { type = "note", midi = midi, pitch = pitch, _dur = dur or 0.1 } end

local function fixture()
    local m1 = { { time = 0.235, _events = { note(71, "B:4") } },
                 { time = 0.851, _events = { note(69, "A:4") } },
                 time = 0, duration = 1 }
    local m2 = { { time = 0.1, _events = { note(67, "G:4") } },
                 time = 1, duration = 1, tempo = { bpm = 120, referenceNote = "quarter" } }
    local rhythm = { { time = 0.159, _events = { note(71, "B:4", 0.107) } },
                     { time = 1.5, _events = { note(72, "C:5") } },
                     id = "rhythm-pattern-stave", duration = 2, measures = { m1, m2 } }
    local pattern = { { time = 0.32, _events = { note(64, "E:4") } },
                      { time = 0.54, _events = { note(67, "G:4"), note(71, "B:4") } },
                      { time = 0.6, _events = { { type = "rest" } } },
                      { time = 0.7, _events = { { type = "note", pitch = "?" } } },
                      id = "pattern-stave", duration = 1,
                      measures = { { { time = 0.32, _events = { note(64, "E:4") } }, time = 0, duration = 1 } } }
    return { modules = { ["rhythm-pattern"] = { rhythm }, pattern = { pattern } } }
end

local score = fixture()
local rhythm = score.modules["rhythm-pattern"][1]
local pattern = score.modules.pattern[1]

-- get
check("get default instance", SvgModules.get(score, "rhythm-pattern") == rhythm, true)
check("get explicit instance 1", SvgModules.get(score, "pattern", 1) == pattern, true)
check("get measure 2", SvgModules.get(score, "rhythm-pattern", 1, 2) == rhythm.measures[2], true)

local ok, err = pcall(SvgModules.get, score, "nope")
check("get unknown name fails", ok, false)
check("get unknown name lists names", tostring(err):find("pattern, rhythm-pattern", 1, true) ~= nil, true)
check("get unknown name quotes it", tostring(err):find('"nope"', 1, true) ~= nil, true)
ok, err = pcall(SvgModules.get, score, "pattern", 3)
check("get bad instance fails", ok, false)
check("get bad instance msg", tostring(err):find("pattern has 1 instance(s), not 3", 1, true) ~= nil, true)
ok, err = pcall(SvgModules.get, score, "rhythm-pattern", 1, 5)
check("get bad measure fails", ok, false)
check("get bad measure msg", tostring(err):find("has 2 measure(s), not 5", 1, true) ~= nil, true)
ok, err = pcall(SvgModules.get, {}, "x")
check("get with no modules table fails cleanly", tostring(err):find("no module", 1, true) ~= nil, true)

-- bpm
check("bpm own tempo", SvgModules.bpm(rhythm.measures[2], 90), 120)
check("bpm fallback to module tempo", SvgModules.bpm(rhythm.measures[1], { tempo = { bpm = 100 } }), 100)
check("bpm fallback to number", SvgModules.bpm(rhythm.measures[1], 90), 90)
check("bpm skips module without tempo, takes number", SvgModules.bpm(rhythm, {}, 77), 77)
check("bpm nil when none", SvgModules.bpm(rhythm), nil)
check("bpm nil when fallbacks empty", SvgModules.bpm(rhythm, rhythm), nil)

-- loopable
local loop = SvgModules.loopable(rhythm)
check("loopable length", #loop, 2)
check("loopable last _dur", loop[2]._dur, 2 - 1.5)
check("loopable last keeps time", loop[2].time, 1.5)
check("loopable last keeps events", loop[2]._events == rhythm[2]._events, true)
check("loopable export not mutated", rhythm[2]._dur, nil)
check("loopable earlier same reference", loop[1] == rhythm[1], true)
check("loopable last is a copy", loop[2] ~= rhythm[2], true)
check("loopable empty stream", #SvgModules.loopable({ duration = 1 }), 0)
check("loopable empty returns table", type(SvgModules.loopable({})), "table")

-- sequence / join
check("sequence duration to barline", SvgModules.sequence(rhythm):duration(), 2)
check("sequence duration measure", SvgModules.sequence(rhythm.measures[1]):duration(), 1)
check("join duration sums",
    SvgModules.join(rhythm, pattern):duration(), rhythm.duration + pattern.duration)
check("join three", SvgModules.join(rhythm.measures[1], rhythm.measures[2], pattern):duration(), 3)

-- pitchSlots
local slots = SvgModules.pitchSlots(pattern)
check("pitchSlots count (rest and pitchless skipped)", #slots, 2)
check("pitchSlots single", table.concat(slots[1], ","), "64")
check("pitchSlots chord kept", table.concat(slots[2], ","), "67,71")
check("pitchSlots empty stream", #SvgModules.pitchSlots({}), 0)
local mixed = { { time = 0, _events = { { type = "note", pitch = "?" }, note(60, "C:4") } }, duration = 1 }
check("pitchSlots drops midi-less event only", table.concat(SvgModules.pitchSlots(mixed)[1], ","), "60")

-- onsets
local phases, midis = SvgModules.onsets(pattern)
check("onsets count (rest and pitchless skipped)", #phases, 2)
check("onsets phase 1", phases[1], 0.32)
check("onsets phase 2", phases[2], 0.54)
check("onsets first note of chord", midis[2], 67)
check("onsets midis parallel", #midis, #phases)
local ph2 = SvgModules.onsets(rhythm)
check("onsets phase = time/duration", ph2[2], 0.75)

-- cycle
local c = SvgModules.cycle({ "a", "b", "c" })
check("cycle index starts 0", c.index, 0)
check("cycle next 1", c:next(), "a")
check("cycle index 1", c.index, 1)
c:next(); c:next()
check("cycle wraps", c:next(), "a")
check("cycle index after wrap", c.index, 1)
c:reset()
check("cycle reset index", c.index, 0)
check("cycle after reset", c:next(), "a")
ok, err = pcall(SvgModules.cycle, {})
check("cycle empty asserts", ok, false)
check("cycle empty msg", tostring(err):find("empty list", 1, true) ~= nil, true)

-- describe
local text = SvgModules.describe(rhythm, "rhythm")
check("describe is string", type(text), "string")
check("describe measure count", text:find("2 measures", 1, true) ~= nil, true)
check("describe pitch name", text:find("B:4", 1, true) ~= nil, true)
check("describe label and id", text:find("rhythm (rhythm-pattern-stave)", 1, true) ~= nil, true)
check("describe tempo shown", text:find("tempo 120", 1, true) ~= nil, true)
check("describe rest event", SvgModules.describe(
    { id = "x", duration = 1, measures = { { { time = 0, _events = { { type = "rest" } } }, time = 0, duration = 1 } } }
    ):find("rest", 1, true) ~= nil, true)

print(fails == 0 and "\nall ok" or ("\n" .. fails .. " FAILED"))
os.exit(fails == 0 and 0 or 1)
