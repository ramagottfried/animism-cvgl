-- File: servers/tests/lua/test_svgscore.lua
--
-- Standalone regression tests for lib.SvgScore's resolver: the expression
-- BPF (dynamics + hairpins), its exact slicing, curve classification and
-- slicing, and the player's handler dispatch / persistence switch. Not wired
-- into the C++ cvgl_tests binary -- run it from the repo root:
--
--   luajit servers/tests/lua/test_svgscore.lua
--
-- The engine globals (`sc`, `printc`) and the MapOSC bundle are stubbed, as
-- in test_sc_param.lua. The design is docs/score-to-sound.md.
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

local DYN = { pp = 0.1, p = 0.2, mf = 0.5, f = 0.7, ff = 0.85 }

-- ---------------------------------------------------------------------------
-- Fixture. bpm 60 so beats == seconds. One flat stream, as the export is.
--
--   cb: note 0.5-1.5, wedge 0.5->1.0 (from nil, to f, toTime 2.3), f at 2.3,
--       note 1.6-2.1 (in the gap between the tip and toTime),
--       p at 3.0, note 2.5-3.5 (straddles the step),
--       written cresc. at 4.0 (no endTime, toTime 5.0, to ff), note 4.0-5.0,
--       note 3.6-4.5 (begins before the wedge, ends inside it)
--   fl: note 0-1 under nothing, curve `breath` 2-4 (linear 0.2->0.8), notes 2-3 and 5-6,
--       dynamic "sfz" at 0 -- not in DYN
--   foo: curve `env` 6-8, no notes -> standalone
--   tr: curve `traj` xy -> skipped
-- ---------------------------------------------------------------------------
local stream = {
    { time = 0.0, events = {
        { type = "note", instrument = "fl", midi = 60, duration = 1 },
        { type = "dynamic", instrument = "fl", value = "sfz" },
    } },
    { time = 0.5, events = {
        { type = "note", instrument = "cb", midi = 40, duration = 1 },
        { type = "hairpin", instrument = "cb", direction = "cresc", endTime = 1.0, from = nil, to = "f", toTime = 2.3 },
    } },
    { time = 1.6, events = { { type = "note", instrument = "cb", midi = 41, duration = 0.5 } } },
    { time = 2.0, events = {
        { type = "curve", instrument = "fl", name = "breath", duration = 2,
          lookup = { x = { 0, 1 }, y = { 0.2, 0.8 }, path_mode = "env" } },
        { type = "note", instrument = "fl", midi = 62, duration = 1 },
        { type = "curve", instrument = "tr", name = "traj", duration = 2,
          lookup = { x = { 0, 1 }, y = { 0, 1 }, path_mode = "xy" } },
    } },
    { time = 2.3, events = { { type = "dynamic", instrument = "cb", value = "f" } } },
    { time = 2.5, events = { { type = "note", instrument = "cb", midi = 42, duration = 1 } } },
    { time = 3.0, events = { { type = "dynamic", instrument = "cb", value = "p" } } },
    { time = 3.6, events = { { type = "note", instrument = "cb", midi = 43, duration = 0.9 } } },
    { time = 4.0, events = {
        { type = "hairpin", instrument = "cb", direction = "cresc", from = nil, to = "ff", toTime = 5.0 },
        { type = "note", instrument = "cb", midi = 44, duration = 1 },
    } },
    { time = 5.0, events = {
        { type = "dynamic", instrument = "cb", value = "ff" },
        { type = "note", instrument = "fl", midi = 64, duration = 1 },
    } },
    { time = 6.0, events = {
        { type = "curve", instrument = "foo", name = "env", duration = 2,
          lookup = { x = { 0, 1 }, y = { 1, 0 }, path_mode = "env" } },
    } },
}

local score = SvgScore.new(stream, { bpm = 60 })

-- ---------------------------------------------------------------------------
-- Scan
-- ---------------------------------------------------------------------------
print("-- scan")
check("xy curve skipped at scan", (#warnings == 1) and warnings[1]:match("traj at 2.000 is xy") ~= nil, true)
check("fl breath is a context curve", score.contextCurves.fl and score.contextCurves.fl.breath ~= nil, true)
check("foo env is standalone", score.standaloneCurves.foo and score.standaloneCurves.foo.env ~= nil, true)
check("tr never indexed", score.contextCurves.tr == nil and score.standaloneCurves.tr == nil, true)
check("expression before resolve raises", pcall(score.expression, score, "cb", 1), false)

-- ---------------------------------------------------------------------------
-- Resolve
-- ---------------------------------------------------------------------------
print("-- resolve")
warnings = {}
score:resolve(DYN)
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
check("  trace", how, "expr 0.50..0.70 (3 pts)")

p, how = score:sliceExpression("cb", 1.6, 2.1)
check("note in the tip..toTime gap: flat at the arrival", p.offset, 0.7)
check("  flat -> scalar param (scale 0)", p.scale, 0)
check("  trace", how, "expr 0.70 (flat)")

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
-- curve() / sliceCurve()
-- ---------------------------------------------------------------------------
print("-- curves")
check("curve read mid-stave", score:curve("fl", "breath", 3.0), 0.5)
check("curve read outside its stave: nil", score:curve("fl", "breath", 1.0), nil)
check("unknown curve: nil", score:curve("fl", "nope", 3.0), nil)

p, how = score:sliceCurve("fl", "breath", 2.0, 3.0, 4)
check("context curve over a note inside the stave", arr(p.env.y), "0.2,0.275,0.35,0.425,0.5")
check("  trace names the curve and the sample count", how, "curve breath (sampled 5)")
check("note entirely outside the stave: nil", score:sliceCurve("fl", "breath", 5.0, 6.0, 4), nil)
p = score:sliceCurve("fl", "breath", 3.5, 4.5, 2)
check("note half outside: phases cover only the overlap", arr(p.env.x), "0,0.25,0.5")
check("  values from the overlap", arr(p.env.y), "0.65,0.725,0.8")

-- ---------------------------------------------------------------------------
-- Player: dispatch, resolution, default spawn, persistence switch
-- ---------------------------------------------------------------------------
print("-- player")
local ORCH = {
    cb  = { def = "sinewave", args = { freq_mode = 1 } },
    fl  = { def = "sinewave", curves = { breath = "lpFreq" } },
    foo = { def = "noiseSynth", amp = 0.6 },
}

local function run(opts, stop)
    sc = newPool()
    local out = newOut()
    local seen = {}
    opts.orch = opts.orch or ORCH
    opts.dyn = DYN
    local player = SvgScore.new(stream, { bpm = 60 }):player(opts)
    for i = 0, (stop or 9) * 10 do player:tick(out, i / 10, nil) end
    player:stop(out)
    return out, player
end

warnings = {}
local out = run({})
check("no ORCH entry for tr is not warned (it never spawns)", #warnings > 0 and warnings[#warnings]:match("'tr'"), nil)
check("every note (8) and the standalone curve spawn", out:count("/s_new$"), 9)
check("nothing spawned persistent without a hold handler", next(sc.keys), nil)

local resolved = {}
out = run({ handlers = {
    note = { on = function(v, r) resolved[#resolved + 1] = r end },
    curve = { on = function(v, r) resolved[#resolved + 1] = r end },
} })
check("override replaces the default spawn", out:count("/s_new$"), 0)
check("every onset resolved: 8 notes + 3 curves", #resolved, 11)
local byKey = {}
for _, r in ipairs(resolved) do
    byKey[r.inst .. ":" .. tostring(r.member.midi or r.member.name)] = r
end
local r = byKey["cb:40"]
check("r.dur in seconds", r.dur, 1)
check("r.params.freq from midi", r.params.freq.offset, 40)
check("r.params.amp is the exact slice", arr(r.params.amp.env.y), "0.5,0.7,0.7")
check("r.orch is the ORCH entry verbatim", r.orch == ORCH.cb, true)
check("r.key absent without hold", r.key, nil)
r = byKey["fl:62"]
check("context curve arrives under its ORCH alias", r.params.lpFreq ~= nil, true)
check("  default curveSamples 16 -> 17 points", #r.params.lpFreq.env.y, 17)
check("  breath itself is not a param", r.params.breath, nil)
r = byKey["fl:64"]
check("note outside the context curve's stave gets no lpFreq", r.params.lpFreq, nil)
r = byKey["foo:env"]
check("standalone curve resolved", r.role, "standalone")
check("  its curve under its own name", r.params.env ~= nil, true)
check("  amp from ORCH.amp", r.params.amp.offset, 0.6)
r = byKey["tr:traj"]
check("xy curve resolves to role xy, no params", r.role == "xy" and r.params == nil, true)

-- persistence: a hold handler on note makes notes persistent, not curves
local holds, offs = 0, 0
out = run({ handlers = {
    note = {
        hold = function(v, r, output) holds = holds + 1; check_key = r.key end,
        off = function(v, r, output) offs = offs + 1; SvgScore.handlers.note.off(v, r, output) end,
    },
} })
-- /s_new is (def, node_id, action, target, ...); a persistent node's id is
-- the one its key was registered under.
local keyed = {}
for _, id in pairs(sc.issued) do keyed[id] = true end
local persistent, transient = 0, 0
for _, m in ipairs(out.msgs) do
    if m.addr:match("/s_new$") then
        if keyed[m.args[2]] then persistent = persistent + 1 else transient = transient + 1 end
    end
end
check("notes spawn persistent (8, under registered keys)", persistent, 8)
check("the standalone curve still spawns transient", transient, 1)
check("hold ticks dispatched for persistent notes", holds > 0, true)
check("hold sees r.key", check_key ~= nil and check_key:match("^cb%.note%.%d+$") ~= nil or check_key:match("^fl%.note%.%d+$") ~= nil, true)
check("off dispatched once per note (8 notes)", offs, 8)
-- the stub never clears a key (no /n_end), so every note is still registered at its -1
check("default off frees each persistent note still registered", out:count("/n_free$"), 8)
check("  and clears its key client-side", next(sc.keys), nil)

-- a key the engine already reclaimed on /n_end is left alone
sc = newPool()
local o2 = newOut()
local pl2 = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH, dyn = DYN, handlers = { note = { hold = function() end } } }
for i = 0, 7 do pl2:tick(o2, i / 10, nil) end       -- fl 60 and cb 40 sounding, persistent
sc.keys = {}                                         -- as if /n_end had cleared both
pl2:stop(o2)
check("off on an already-ended node sends no /n_free", o2:count("/n_free$"), 0)
check("transient voices never get a /n_free", (function()
    sc = newPool(); local o = newOut()
    local pl = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH, dyn = DYN }
    for i = 0, 90 do pl:tick(o, i / 10, nil) end
    pl:stop(o)
    return o:count("/n_free$") end)(), 0)

-- handler merge is per function: an `off` override keeps the default `on`
out = run({ handlers = { note = { off = function() end } } })
check("off-only override keeps the default spawn", out:count("/s_new$"), 9)

-- stop() runs off through the handlers for what is still sounding
offs = 0
local out2, player = (function()
    sc = newPool()
    local o = newOut()
    local pl = SvgScore.new(stream, { bpm = 60 }):player{ orch = ORCH, dyn = DYN,
        handlers = { note = { off = function() offs = offs + 1 end } } }
    for i = 0, 7 do pl:tick(o, i / 10, nil) end -- 0.7s in: fl 60 and cb 40 sounding
    pl:stop(o)
    return o, pl
end)()
check("stop() offs every sounding voice", offs, 2)

check("player without orch raises", pcall(function() SvgScore.new(stream, { bpm = 60 }):player{ dyn = DYN } end), false)
check("new without bpm raises", pcall(SvgScore.new, stream, {}), false)

-- ---------------------------------------------------------------------------
print(string.format("\n%d failure(s)", fails))
os.exit(fails == 0 and 0 or 1)
