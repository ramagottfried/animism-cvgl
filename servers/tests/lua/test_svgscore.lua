-- The fake pool stands in for the global `sc` (typed as cvgl.SuperColliderManager so
-- lib code keeps the real type) but carries test-only fields.
---@diagnostic disable: undefined-field, inject-field
-- File: servers/tests/lua/test_svgscore.lua
--
-- Standalone regression tests for lib.SvgScore's resolver: the expression
-- BPF (dynamics + hairpins, now per instrument through its own `dyn`), its
-- exact slicing, curve classification and slicing, `dynamics()`, and the
-- player's `r` resolution / on-hold-off dispatch through the instrument
-- (ORCH) entries, the persistence switch and `stop()`. Not wired into the
-- C++ cvgl_tests binary -- run it from the repo root:
--
--   luajit servers/tests/lua/test_svgscore.lua
--
-- The engine globals (`sc`, `printc`) and the MapOSC bundle are stubbed, as
-- in test_sc_lib.lua. The design is docs/score-to-sound.md.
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

local function arr(t)
    local o = {}
    for i, v in ipairs(t) do o[i] = string.format("%g", math.floor(v * 1e4 + 0.5) / 1e4) end
    return table.concat(o, ",")
end

-- ---------------------------------------------------------------------------
-- Stubs
-- ---------------------------------------------------------------------------

local warnings = {}
function printc(_, msg) warnings[#warnings + 1] = msg end

local Pool = {}
Pool.__index = Pool
---@return cvgl.SuperColliderManager
local function newPool()
    return setmetatable({ slots = {}, next_id = 100, node = 2000, keys = {}, issued = {} }, Pool)
end
function Pool:poolBufferFor(node_id, arg_name)
    local key = tostring(node_id) .. "/" .. arg_name
    if self.slots[key] then return self.slots[key], false end
    self.next_id = self.next_id + 1
    self.slots[key] = self.next_id
    return self.next_id, true
end
function Pool:configurePool() end
function Pool:nextID() self.node = self.node + 1; return self.node end
function Pool:releaseNode() end
function Pool:voiceGroup() return 1500 end
function Pool:groupID() return -1 end
function Pool:persistentID(key, create)
    if self.keys[key] then return self.keys[key], false end
    if not create then return -1, false end
    self.keys[key] = self:nextID()
    self.issued[key] = self.keys[key] -- survives clearPersistentID, for the assertions
    return self.keys[key], true
end
function Pool:clearPersistentID(key) self.keys[key] = nil end
sc = newPool()

local Out = {}
Out.__index = Out
local function newOut() return setmetatable({ msgs = {} }, Out) end
function Out:add(addr, ...) table.insert(self.msgs, { addr = addr, args = { ... } }) end
function Out:count(pattern)
    local n = 0
    for _, m in ipairs(self.msgs) do if m.addr:match(pattern) then n = n + 1 end end
    return n
end

local SvgScore = require("lib.SvgScore")
local sc_lib = require("lib.sc")

local DYN = { pp = 0.1, p = 0.2, mf = 0.5, f = 0.7, ff = 0.85 }

-- ---------------------------------------------------------------------------
-- Fixture. bpm 60 so beats == seconds. One flat stream, as the export is.
--
--   cb: note 0.5-1.5, wedge 0.5->1.0 (from nil, to f, toTime 2.3), f at 2.3,
--       note 1.6-2.1 (in the gap between the tip and toTime),
--       p at 3.0, note 2.5-3.5 (straddles the step),
--       written cresc. at 4.0 (no _dur, toTime 5.0, to ff), note 4.0-5.0,
--       note 3.6-4.5 (begins before the wedge, ends inside it)
--   fl: note 0-1 under nothing, curve `breath` 2-4 (linear 0.2->0.8), notes 2-3 and 5-6,
--       dynamic "sfz" at 0 -- not in DYN; the 5-6 note carries a gliss: flat for half
--       the note, then 2 staff steps up (E4 -> G4, i.e. +3 semitones through the ladder)
--   foo: curve `env` 6-8, no notes -> standalone
--   tr: curve `traj` xy -> skipped
-- ---------------------------------------------------------------------------
local stream = {
    { time = 0.0, _events = {
        { type = "note", instrument = "fl", midi = 60, _dur = 1 },
        { type = "dynamic", instrument = "fl", value = "sfz" },
    } },
    { time = 0.5, _events = {
        { type = "note", instrument = "cb", midi = 40, _dur = 1 },
        { type = "hairpin", instrument = "cb", direction = "cresc", _dur = 0.5, from = nil, to = "f", toTime = 2.3 },
    } },
    { time = 1.6, _events = { { type = "note", instrument = "cb", midi = 41, _dur = 0.5 } } },
    { time = 2.0, _events = {
        { type = "curve", instrument = "fl", name = "breath", _dur = 2,
          lookup = { x = { 0, 1 }, y = { 0.2, 0.8 }, path_mode = "env", buffer = "p1~fl~breath" } },
        { type = "note", instrument = "fl", midi = 62, _dur = 1 },
        { type = "curve", instrument = "tr", name = "traj", _dur = 2,
          lookup = { x = { 0, 1 }, y = { 0, 1 }, path_mode = "xy" } },
    } },
    { time = 2.3, _events = { { type = "dynamic", instrument = "cb", value = "f" } } },
    { time = 2.5, _events = { { type = "note", instrument = "cb", midi = 42, _dur = 1 } } },
    { time = 3.0, _events = { { type = "dynamic", instrument = "cb", value = "p" } } },
    { time = 3.6, _events = { { type = "note", instrument = "cb", midi = 43, _dur = 0.9 } } },
    { time = 4.0, _events = {
        { type = "hairpin", instrument = "cb", direction = "cresc", from = nil, to = "ff", toTime = 5.0 },
        { type = "note", instrument = "cb", midi = 44, _dur = 1 },
    } },
    { time = 5.0, _events = {
        { type = "dynamic", instrument = "cb", value = "ff" },
        { type = "note", instrument = "fl", midi = 64, _dur = 1,
          gliss = { x = { 0, 0.5, 1 }, y = { 0, 0, 2 }, path_mode = "env",
                    semitones = { x = { -1, 0, 1, 2, 3 }, y = { -1, 0, 1, 3, 5 } } } },
    } },
    { time = 6.0, _events = {
        { type = "curve", instrument = "foo", name = "env", _dur = 2,
          lookup = { x = { 0, 1 }, y = { 1, 0 }, path_mode = "env", buffer = "p1~foo~env" } },
    } },
}

local score = SvgScore.new(stream, { bpm = 60 })

-- ---------------------------------------------------------------------------
-- Scan
-- ---------------------------------------------------------------------------
print("-- scan")
check("xy curve skipped at scan", (#warnings == 1) and warnings[1]:match("traj at 2.000 is xy") ~= nil, true)
check("fl breath is a context curve", score.curves.fl and score.curves.fl.breath ~= nil, true)
check("  fl role", score:curveRole("fl"), "context")
check("foo env is standalone", score.curves.foo and score.curves.foo.env ~= nil, true)
check("  foo role", score:curveRole("foo"), "standalone")
check("tr never indexed", score.curves.tr == nil, true)
check("expression before resolve raises", pcall(score.expression, score, "cb", 1), false)

-- ---------------------------------------------------------------------------
-- Resolve -- each instrument through its own `dyn` (tr has no entry at all)
-- ---------------------------------------------------------------------------
print("-- resolve")
local ORCH0 = {
    cb  = { dyn = DYN },
    fl  = { dyn = DYN },
    foo = { dyn = DYN },
}
warnings = {}
score:resolve(ORCH0)
check("unknown dynamic warned", #warnings == 1 and warnings[1]:match("'sfz'") ~= nil, true)
check("fl reads mf under an unknown dynamic", score:expression("fl", 0.5), 0.5)

local ramp = score.expr.cb.ramps[1]
check("wedge from nil -> hold level at t0 (mf)", ramp.y0, 0.5)
check("wedge to f", ramp.y1, 0.7)
check("wedge ends at the drawn tip, not toTime", ramp.t1, 1.0)
local written = score.expr.cb.ramps[2]
check("written hairpin ends at toTime", written.t1, 5.0)
check("written hairpin from hold (p)", written.y0, 0.2)
check("written hairpin to ff", written.y1, 0.85)

-- ---------------------------------------------------------------------------
-- expression(): lerp under a ramp, hold after the tip, step at a dynamic
-- (bpm 60 -- score seconds == beats)
-- ---------------------------------------------------------------------------
print("-- expression")
check("mid-wedge lerp", score:expression("cb", 0.75), 0.6)
check("after the tip, before toTime: holds the arrival", score:expression("cb", 1.8), 0.7)
check("at toTime: f", score:expression("cb", 2.3), 0.7)
check("after p: p", score:expression("cb", 3.2), 0.2)
check("nothing authored yet: mf", score:expression("cb", 0.1), 0.5)
check("unknown instrument: mf", score:expression("zz", 9), 0.5)

-- ---------------------------------------------------------------------------
-- sliceExpression(): the cases in docs/score-to-sound.md
-- ---------------------------------------------------------------------------
print("-- sliceExpression")
local p, how = score:sliceExpression("cb", 0.5, 1.5)
check("first cb note: {0.5 0.7 0.7 0.7} not {0.5 0.7 0.5 0.5}", arr(p.env.y), "0.5,0.7,0.7")
check("  its phases", arr(p.env.x), "0,0.5,1")
check("  desc", how, "0.50..0.70 (3 pts)")

p, how = score:sliceExpression("cb", 1.6, 2.1)
check("note in the tip..toTime gap: flat at the arrival", p.offset, 0.7)
check("  flat -> scalar param (scale 0)", p.scale, 0)
check("  desc", how, "0.70 (flat)")

p = score:sliceExpression("cb", 2.5, 3.5)
check("note straddling a step: the step stays a step", arr(p.env.y), "0.7,0.7,0.2,0.2")
check("  pre-step knot sits 1e-6 before the step", arr(p.env.x), "0,0.5,0.5,1")
check("  pre-step phase strictly below the step phase", p.env.x[2] < p.env.x[3], true)

p = score:sliceExpression("cb", 3.6, 4.5)
check("note starting before a wedge, ending inside it", arr(p.env.y), "0.2,0.2,0.525")
check("  ramp start knot at its true phase", arr(p.env.x), "0,0.4444,1")

p = score:sliceExpression("cb", 4.0, 5.0)
check("note under the whole written cresc.", arr(p.env.y), "0.2,0.85")

p = score:sliceExpression("fl", 0, 1)
check("nothing authored: scalar mf", p.offset, 0.5)

-- ---------------------------------------------------------------------------
-- curve() / curveWindow()
-- ---------------------------------------------------------------------------
print("-- curves")
do
    local entry = score.curves.fl.breath[1].entries[1]
    check("Lookup not built at load", entry.lk, nil)
    score:curve("fl", "breath", 3.0)
    check("Lookup built by the first read", entry.lk ~= nil, true)
    local lk = entry.lk
    score:curve("fl", "breath", 3.5)
    check("  and cached", entry.lk == lk, true)
end
check("curve read mid-stave", score:curve("fl", "breath", 3.0), 0.5)
check("curve read outside its stave: nil", score:curve("fl", "breath", 1.0), nil)
check("unknown curve: nil", score:curve("fl", "nope", 3.0), nil)

p, how = score:curveWindow("fl", "breath", 2.0, 3.0)
check("curveWindow inside one stave: bezier buffer", p.bezier, "p1~fl~breath")
check("  window p0", p.window[1], 0)
check("  window p1", p.window[2], 0.5)
check("  desc names buffer and window", how, "p1~fl~breath [0.000..0.500]")
check("note entirely outside the stave: nil", score:curveWindow("fl", "breath", 5.0, 6.0), nil)
p = score:curveWindow("fl", "breath", 3.0, 5.0)
check("note overhanging the end: p0", p.window[1], 0.5)
check("  p1 past 1, unclamped", p.window[2], 1.5)

-- A two-stave line (one buffer): contiguous t0s, 4 + 2 beats. Two same-named
-- curves with different buffers stay separate lines.
local lineScore = SvgScore.new({
    { time = 0, _events = {
        { type = "note", instrument = "ob", midi = 60, _dur = 1 },
        { type = "curve", instrument = "ob", name = "env", _dur = 4,
          lookup = { x = { 0, 1 }, y = { 0, 1 }, path_mode = "env", buffer = "A" } } } },
    { time = 4, _events = {
        { type = "curve", instrument = "ob", name = "env", _dur = 2,
          lookup = { x = { 0, 1 }, y = { 1, 0 }, path_mode = "env", buffer = "A" } } } },
    { time = 8, _events = {
        { type = "curve", instrument = "ob", name = "env", _dur = 2,
          lookup = { x = { 0, 1 }, y = { 1, 0 }, path_mode = "env", buffer = "B" } } } },
}, { bpm = 60 })
check("two staves, one buffer: one line", #lineScore.curves.ob.env, 2)
p = lineScore:curveWindow("ob", "env", 3.0, 5.0)
check("note spanning the break: one window over the line, p0", p.window[1], 0.5)
check("  p1", string.format("%.4f", p.window[2]), "0.8333")
check("  buffer", p.bezier, "A")
p = lineScore:curveWindow("ob", "env", 8.5, 9.5)
check("different buffer: separate line", p.bezier, "B")
check("  window within it", string.format("%.2f..%.2f", p.window[1], p.window[2]), "0.25..0.75")

local okStale, errStale = pcall(SvgScore.new, {
    { time = 0, _events = {
        { type = "curve", instrument = "ob", name = "env", _dur = 2,
          lookup = { x = { 0, 1 }, y = { 0, 1 }, path_mode = "env" } } } },
}, { bpm = 60 })
check("missing buffer throws at load", okStale, false)
check("  names the instrument, curve and re-export", (tostring(errStale):match("env on ob")
    and tostring(errStale):match("export_all")) ~= nil, true)

-- ---------------------------------------------------------------------------
-- Player: r resolution, on/hold/off dispatch through the instrument, the
-- persistence switch, stop()
-- ---------------------------------------------------------------------------
print("-- player")

local function run(orch, stop)
    sc = newPool()
    local out = newOut()
    local player = SvgScore.new(stream, { bpm = 60 }):player{ orch = orch }
    for i = 0, (stop or 9) * 10 do player:tick(nil, nil, out, nil, i / 10, i / 10, "timer") end
    player:stop(out)
    return out, player
end

-- 8 notes + 1 standalone curve = 9 onsets; tr never dispatched (and never
-- warned about, having no entry); dynamic/hairpin/context curve members
-- never reach `on`.
warnings = {}
local onset = {}
local ORCH = {
    cb  = { dyn = DYN, on = function(v, r) onset[#onset + 1] = r end },
    fl  = { dyn = DYN, on = function(v, r) onset[#onset + 1] = r end },
    foo = { dyn = DYN, on = function(v, r) onset[#onset + 1] = r end },
}
local out, player = run(ORCH)
local trWarned = false
for _, w in ipairs(warnings) do if w:match("'tr'") then trWarned = true end end
check("no ORCH entry for tr is not warned (it never spawns)", trWarned, false)
check("every note (8) and the standalone curve (1) resolve: 9 onsets", #onset, 9)

local byKey = {}
for _, r in ipairs(onset) do
    byKey[r.inst .. ":" .. tostring(r.event.midi or r.event.name)] = r
end

local r = byKey["cb:40"]
check("r.role note", r.role, "note")
check("r.midi", r.midi, 40)
check("r.dur in seconds", r.dur, 1)
check("r.expr is the exact slice", arr(r.expr.env.y), "0.5,0.7,0.7")
check("r.orch is the ORCH entry verbatim", r.orch == ORCH.cb, true)
check("r.key absent without hold", r.key, nil)
check("r.score is the score", r.score == player.score, true)
check("cb:40 dynamics: the hairpin, one entry", #r.dynamics, 1)
check("  its t0/t1/to", r.dynamics[1].t0 == 0.5 and r.dynamics[1].t1 == 1.0 and r.dynamics[1].to == "f", true)

r = byKey["cb:42"]
check("cb:42 dynamics: the p mark, one entry", #r.dynamics, 1)
check("  value p at t 3.0", r.dynamics[1].value == "p" and r.dynamics[1].t == 3.0, true)

r = byKey["cb:44"]
check("cb:44 dynamics: written hairpin + ff mark, two entries", #r.dynamics, 2)
check("  hairpin first (sorted by time)", r.dynamics[1].t0 == 4.0 and r.dynamics[1].t1 == 5.0, true)
check("  ff mark second", r.dynamics[2].value == "ff" and r.dynamics[2].t == 5.0, true)

r = byKey["fl:62"]
check("fl:62 r.curves.breath present", r.curves.breath ~= nil, true)
check("  a bezier phrase over the line's buffer", r.curves.breath.bezier, "p1~fl~breath")
check("  window over the note: 0..0.5", r.curves.breath.window[1] .. ".." .. r.curves.breath.window[2], "0..0.5")
r = byKey["fl:64"]
check("fl:64 outside the context curve's stave: no breath", r.curves.breath, nil)
check("fl:64 r.pitch is the sampled gliss: 17 points", #r.pitch.env.y, 17)
check("  starts on the note's midi", r.pitch.env.y[1], 64)
check("  still flat at phase 0.5", r.pitch.env.y[9], 64)
check("  1 step up at phase 0.75 -> E->F is one semitone", r.pitch.env.y[13], 65)
check("  2 steps up at the end -> +3 through the ladder, not 2*12/7", r.pitch.env.y[17], 67)
check("  trace.pitch describes it", r.trace.pitch, "gliss 64.00..67.00 (17 pts)")
check("  trace.expr", type(r.trace.expr), "string")
r = byKey["fl:60"]
check("fl:60 under nothing authored: flat mf", r.expr.offset, 0.5)
check("fl:60 r.pitch flat at midi without a gliss", r.pitch.offset, 60)

r = byKey["foo:env"]
check("foo:env resolved as standalone", r.role, "standalone")
check("  its own curve present", r.curves.env ~= nil, true)
check("  expr flat mf (no dynamics authored on foo)", r.expr.offset, 0.5)
check("  midi nil (a curve event has none)", r.midi, nil)

-- the tick table: the cue's own update args by name, plus scoreTime
local capturedTick
local ORCH_TICK = { cb = { dyn = DYN, on = function(v, r, tick) capturedTick = capturedTick or tick end } }
local out2 = run(ORCH_TICK, 2)
check("tick.output is the bundle passed to :tick", capturedTick.output == out2, true)
check("tick.source is 'timer'", capturedTick.source, "timer")
check("tick.scoreTime is a number", type(capturedTick.scoreTime) == "number", true)

-- persistence: a `hold` on the ENTRY makes that instrument's notes
-- persistent, not a per-note flag; `foo` (no hold) stays transient.
local function keySpawn(output, def, r)
    return sc_lib.spawn_persistent(output, { def = def, key = r.key,
        args = { dur = r.dur, amp = r.expr } })
end

local holds, offs, checkKey = 0, 0, nil
local ORCH_A = {
    cb = { dyn = DYN,
           on = function(v, r, tick) v.data.node = keySpawn(tick.output, "sinewave", r) end,
           hold = function(v, r) holds = holds + 1; checkKey = r.key end },
    fl = { dyn = DYN,
           on = function(v, r, tick) v.data.node = keySpawn(tick.output, "sinewave", r) end,
           hold = function(v, r) holds = holds + 1; checkKey = r.key end },
    foo = { dyn = DYN,
            on = function(v, r, tick)
                v.data.node = sc_lib.spawn(tick.output, { def = "noiseSynth",
                    args = { dur = r.dur, amp = r.expr } })
            end },
}
sc = newPool()
local outA = newOut()
local playerA = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH_A }
for i = 0, 90 do playerA:tick(nil, nil, outA, nil, i / 10, i / 10, "timer") end
playerA:stop(outA)

check("r.key follows inst.note.N", checkKey ~= nil and
    (checkKey:match("^cb%.note%.%d+$") ~= nil or checkKey:match("^fl%.note%.%d+$") ~= nil), true)
check("hold ticks dispatched for persistent notes", holds > 0, true)

-- /s_new is (def, node_id, action, target, ...); a persistent node's id is
-- the one its key was registered under.
local keyed = {}
for _, id in pairs(sc.issued) do keyed[id] = true end
local persistent, transient = 0, 0
for _, m in ipairs(outA.msgs) do
    if m.addr:match("/s_new$") then
        if keyed[m.args[2]] then persistent = persistent + 1 else transient = transient + 1 end
    end
end
check("notes spawn persistent (8, under registered keys)", persistent, 8)
check("the standalone curve still spawns transient", transient, 1)
check("default off frees each persistent note still registered (8)", outA:count("/n_free$"), 8)
check("  and clears its key client-side", next(sc.keys), nil)

-- an entry with its own `off` replaces the default
offs = 0
local ORCH_B = {
    cb = { dyn = DYN,
           on = function(v, r, tick) v.data.node = keySpawn(tick.output, "sinewave", r) end,
           hold = function() end,
           off = function() offs = offs + 1 end },
    fl = { dyn = DYN,
           on = function(v, r, tick) v.data.node = keySpawn(tick.output, "sinewave", r) end,
           hold = function() end,
           off = function() offs = offs + 1 end },
    foo = { dyn = DYN,
            on = function(v, r, tick)
                v.data.node = sc_lib.spawn(tick.output, { def = "noiseSynth",
                    args = { dur = r.dur, amp = r.expr } })
            end },
}
sc = newPool()
local outB = newOut()
local playerB = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH_B }
for i = 0, 90 do playerB:tick(nil, nil, outB, nil, i / 10, i / 10, "timer") end
playerB:stop(outB)
check("off dispatched once per note (8)", offs, 8)
check("own off replaces the default: no /n_free", outB:count("/n_free$"), 0)

-- a key the engine already reclaimed (as if /n_end had cleared it) is left alone
sc = newPool()
local outC = newOut()
local playerC = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH_A }
for i = 0, 7 do playerC:tick(nil, nil, outC, nil, i / 10, i / 10, "timer") end -- fl 60 and cb 40 sounding, persistent
sc.keys = {}                                                                  -- as if /n_end had cleared both
playerC:stop(outC)
check("off on an already-ended node sends no /n_free", outC:count("/n_free$"), 0)

-- stop() runs off through the instrument for whatever is still sounding
local offCalls = {}
local ORCH_STOP = {
    cb = { dyn = DYN, on = function() end, off = function(v, r, tick) offCalls[#offCalls + 1] = tick end },
    fl = { dyn = DYN, on = function() end, off = function(v, r, tick) offCalls[#offCalls + 1] = tick end },
}
sc = newPool()
local outD = newOut()
local playerD = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH_STOP }
for i = 0, 7 do playerD:tick(nil, nil, outD, nil, i / 10, i / 10, "timer") end -- 0.7s in: fl 60 and cb 40 sounding
playerD:stop(outD)
check("stop() offs every sounding voice (2)", #offCalls, 2)
check("stop's tick.source is 'stop'", offCalls[1].source == "stop" and offCalls[2].source == "stop", true)
check("stop's tick.output is the bundle passed to :stop", offCalls[1].output == outD and offCalls[2].output == outD, true)

-- ---------------------------------------------------------------------------
-- Trace: an `on` and an `off` line per voice, through the one formatter
-- ---------------------------------------------------------------------------
print("-- trace")
do
    sc = newPool()
    local ORCH_T = {
        cb = { dyn = DYN, on = function() end },
        fl = { dyn = DYN, on = function() end },
        foo = { dyn = DYN, on = function() end },
    }
    warnings = {}
    local playerT = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH_T, trace = true }
    local outT = newOut()
    for i = 0, 40 do playerT:tick(nil, nil, outT, nil, i / 10, i / 10, "timer") end
    local ons, offs = {}, {}
    for _, w in ipairs(warnings) do
        if w:match("^%[SvgScore%]%s+[%d%.]+s on  ") then ons[#ons + 1] = w end
        if w:match("^%[SvgScore%]%s+[%d%.]+s off ") then offs[#offs + 1] = w end
    end
    check("trace prints an on line", #ons > 0, true)
    check("trace prints an off line when a voice ends", #offs > 0, true)
    check("every on line has an expr field", #ons > 0 and ons[1]:match("| expr ") ~= nil, true)
    check("off line names the note, no expr field", offs[1]:match("note midi=") ~= nil and offs[1]:match("| expr") == nil, true)
    local playerS = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH_T, trace = true }
    for i = 0, 7 do playerS:tick(nil, nil, outT, nil, i / 10, i / 10, "timer") end
    warnings = {}
    playerS:stop(outT)
    local stopOffs = 0
    for _, w in ipairs(warnings) do if w:match("s off ") then stopOffs = stopOffs + 1 end end
    check("stop() traces an off line per sounding voice", stopOffs > 0, true)
end

-- ---------------------------------------------------------------------------
-- Seconds: bpm 120 halves every score-second reading relative to beats
-- ---------------------------------------------------------------------------
print("-- seconds")
local onset120 = {}
local ORCH120 = {
    cb  = { dyn = DYN, on = function(v, r) onset120[#onset120 + 1] = r end },
    fl  = { dyn = DYN, on = function() end },
    foo = { dyn = DYN, on = function() end },
}
local score120 = SvgScore.new(stream, { bpm = 120 }):resolve(ORCH120)
check("expression() in score seconds (bpm 120)", score120:expression("cb", 0.375), 0.6)
check("curve() in score seconds (bpm 120)", score120:curve("fl", "breath", 1.5), 0.5)

local player120 = score120:player{ orch = ORCH120 }
for i = 0, 40 do player120:tick(nil, nil, newOut(), nil, i / 10, i / 10, "timer") end
local r120
for _, rr in ipairs(onset120) do if rr.event.midi == 40 then r120 = rr end end
check("r.dur halves with bpm 120", r120.dur, 0.5)
check("r.dynamics[1].t0 halves with bpm 120", r120.dynamics[1].t0, 0.25)

-- ---------------------------------------------------------------------------
-- Validation
-- ---------------------------------------------------------------------------
print("-- validation")
local function raises(fn)
    local ok, err = pcall(fn)
    return not ok, err
end

local ok1, err1 = raises(function()
    SvgScore.new(stream, { bpm = 60 }):player{ orch = { cb = { on = function() end } } }
end)
check("missing dyn raises naming the instrument", ok1 and err1:match("'cb'") ~= nil and err1:match("dyn") ~= nil, true)

local ok2, err2 = raises(function()
    SvgScore.new(stream, { bpm = 60 }):player{ orch = { cb = { dyn = DYN } } }
end)
check("missing on raises naming the instrument", ok2 and err2:match("'cb'") ~= nil and err2:match("on") ~= nil, true)

check("player without orch raises", pcall(function() SvgScore.new(stream, { bpm = 60 }):player{} end), false)
check("new without bpm raises", pcall(SvgScore.new, stream, {}), false)

-- ---------------------------------------------------------------------------
print(string.format("\n%d failure(s)", fails))
os.exit(fails == 0 and 0 or 1)
