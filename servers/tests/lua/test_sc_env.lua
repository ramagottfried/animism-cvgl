-- File: servers/tests/lua/test_sc_env.lua
--
-- Standalone regression tests for lib.sc's breakpoint envelopes and the single
-- buffer-pooling choke point. Not wired into the C++ cvgl_tests binary --
-- run it directly from the repo root:
--
--   luajit servers/tests/lua/test_sc_env.lua
--
-- The engine globals (`sc`, `printc`) and the MapOSC output bundle are stubbed,
-- so this exercises the Lua logic only. What the SERVER does with the resulting
-- buffers is measured separately in tests/sc/ -- in particular that an x table
-- reaching past max phase is what stops IndexInBetween scanning into stale
-- frames (tests/sc/test_index_in_between.scd).
--
-- Exits non-zero if any assertion fails.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-58s %s  got=%s want=%s",
        name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end

local function arr(t)
    local o = {}
    for i, v in ipairs(t) do o[i] = string.format("%g", v) end
    return table.concat(o, ",")
end

-- ---------------------------------------------------------------------------
-- Stubs
-- ---------------------------------------------------------------------------

function printc(_, msg) print("      [warn] " .. msg) end

-- Fake pool: hands out one bufnum per (node, arg), exactly like the C++ side.
local FakePool = {}
FakePool.__index = FakePool
local function newPool()
    return setmetatable({ slots = {}, next_id = 100, claims = 0 }, FakePool)
end
function FakePool:poolBufferFor(node_id, arg_name)
    local key = tostring(node_id) .. "/" .. arg_name
    if self.slots[key] then return self.slots[key], false end
    self.next_id = self.next_id + 1
    self.slots[key] = self.next_id
    self.claims = self.claims + 1
    return self.next_id, true
end
function FakePool:configurePool() end
function FakePool:nextID() return 4001 end
function FakePool:persistentID() return 5001, false end
function FakePool:voiceGroup() return 1500 end
function FakePool:groupID(name)
    local known = { fx = 1601, decode = 1602 }
    return known[name] or -1
end

-- Fake MapOSC bundle: records every message added.
local FakeOut = {}
FakeOut.__index = FakeOut
local function newOut() return setmetatable({ msgs = {} }, FakeOut) end
function FakeOut:add(addr, ...)
    table.insert(self.msgs, { addr = addr, args = { ... } })
end
function FakeOut:setn_count()
    local n = 0
    for _, m in ipairs(self.msgs) do
        if m.addr:match("/b_setn$") then n = n + 1 end
    end
    return n
end
function FakeOut:find(pattern)
    for _, m in ipairs(self.msgs) do
        if m.addr:match(pattern) then return m end
    end
end

sc = newPool()
local sc_lib = require("lib.sc")

-- ---------------------------------------------------------------------------
print("=== env construction ===")
-- ---------------------------------------------------------------------------

local e1 = sc_lib.env({ x = { 0, 0.5, 1.0 }, y = { 0.7, 0.5, 0.0 } })
check("parallel arrays: x", arr(e1.x), "0,0.5,1")
check("parallel arrays: y", arr(e1.y), "0.7,0.5,0")
check("is_env", sc_lib.is_env(e1), true)

local e2 = sc_lib.env({ { 0, 0.7 }, { 0.5, 0.5 }, { 1.0, 0.0 } })
check("pair list: x", arr(e2.x), "0,0.5,1")
check("pair list: y", arr(e2.y), "0.7,0.5,0")

check("env of an env is a no-op", sc_lib.env(e1) == e1, true)

-- vector.lua's metatable is what makes bulk manipulation work with no new API
local e3 = sc_lib.env({ x = { 0, 1 }, y = { 1, 2 } })
e3.y = e3.y * 0.5
check("y scales elementwise via lib.vector", arr(e3.y), "0.5,1")
e3.y = e3.y + 1
check("y offsets elementwise via lib.vector", arr(e3.y), "1.5,2")

-- ---------------------------------------------------------------------------
print("\n=== expansion and termination ===")
-- ---------------------------------------------------------------------------

local short = sc_lib.env({ x = { 0.0, 0.5 }, y = { 12500, 100 } })
local ex = short:expand("freqEnv")
check("expands to <name>_timeBuf", ex.freq_timeBuf ~= nil, true)
check("expands to <name>_valBuf", ex.freq_valBuf ~= nil, true)
check("x gains a terminator past max phase", arr(ex.freq_timeBuf), "0,0.5,1.001")
check("y holds its last value at the terminator", arr(ex.freq_valBuf), "12500,100,100")
check("x and y stay the same length", #ex.freq_timeBuf == #ex.freq_valBuf, true)

local reaching = sc_lib.env({ x = { 0.0, 0.5, 1.0 }, y = { 0.7, 0.5, 0.0 } })
local ex2 = reaching:expand("ampEnv")
check("x already at 1.0 still gets the margin", arr(ex2.amp_timeBuf),
    "0,0.5,1,1.001")

local over = sc_lib.env({ x = { 0.0, 1.001 }, y = { 1, 0 } })
check("x already past the terminator is left alone",
    arr(over:expand("ampEnv").amp_timeBuf), "0,1.001")

check("key without the Env suffix works too",
    short:expand("freq").freq_timeBuf ~= nil, true)

local named = sc_lib.env({ x = { 0, 1 }, y = { 0, 1 } },
    { time_key = "envX", val_key = "envY" })
local exn = named:expand("anything")
check("explicit key override (non-conforming synths)",
    (exn.envX ~= nil and exn.envY ~= nil), true)

-- Termination must NOT happen at construction, or manipulating x would
-- silently rescale the terminator and reintroduce the out-of-range scan.
local manip = sc_lib.env({ x = { 0, 1.0 }, y = { 0, 1 } })
check("construction does not pre-terminate", arr(manip.x), "0,1")
manip.x = manip.x * 0.5
check("x can be scaled freely", arr(manip.x), "0,0.5")
check("terminator applied after manipulation",
    arr(manip:expand("aEnv").a_timeBuf), "0,0.5,1.001")

-- ---------------------------------------------------------------------------
print("\n=== resample (curves baked client-side) ===")
-- ---------------------------------------------------------------------------

local ramp = sc_lib.env({ x = { 0, 1 }, y = { 0, 1 } })
local lin = ramp:resample(5)
check("resample point count", #lin.x, 5)
check("resample keeps endpoints", lin.y[1] .. "," .. lin.y[5], "0,1")
check("linear resample is linear at the midpoint", string.format("%g", lin.y[3]), "0.5")

local eased = ramp:resample(5, function(p) return p * p end)
check("easing bends the curve at the midpoint", string.format("%g", eased.y[3]), "0.25")
check("easing keeps endpoints", eased.y[1] .. "," .. eased.y[5], "0,1")

check("reverse mirrors y", arr(sc_lib.env({ x = { 0, 0.5, 1 }, y = { 1, 2, 3 } }):reverse().y),
    "3,2,1")

-- ---------------------------------------------------------------------------
print("\n=== pooling: one slot per (node, arg), rewritten in place ===")
-- ---------------------------------------------------------------------------

sc = newPool()
local out = newOut()

local args1 = sc_lib.resolve_args(out, 4001, {
    ampEnv = sc_lib.env({ x = { 0, 1 }, y = { 0, 1 } }),
    freq = 440,
})
check("scalar args pass through", args1.freq, 440)
check("both halves of the pair are pointed at",
    (args1.amp_timeBuf ~= nil and args1.amp_valBuf ~= nil), true)
check("one env writes two buffers", out:setn_count(), 2)
check("two slots claimed", sc.claims, 2)

-- Second update to the SAME node: rewrite in place, claim nothing new, and
-- do not re-point the synth (the bufnum has not changed).
local out2 = newOut()
local args2 = sc_lib.resolve_args(out2, 4001, {
    ampEnv = sc_lib.env({ x = { 0, 1 }, y = { 1, 0 } }),
})
check("re-update writes the buffers again", out2:setn_count(), 2)
check("re-update claims no new slots", sc.claims, 2)
check("re-update sends no bufnum args", next(args2) == nil, true)

-- A different node gets its own slots.
sc_lib.resolve_args(newOut(), 4002, {
    ampEnv = sc_lib.env({ x = { 0, 1 }, y = { 0, 1 } }),
})
check("a different node claims its own slots", sc.claims, 4)

-- A plain table arg (not an env) still pools, under its own name.
sc = newPool()
local out3 = newOut()
local args3 = sc_lib.resolve_args(out3, 4001, { outAmpBuf = { 1, 0, 0.5, 0, 0 } })
check("plain table arg still pools", args3.outAmpBuf ~= nil, true)
check("plain table arg writes one buffer", out3:setn_count(), 1)
sc_lib.resolve_args(newOut(), 4001, { outAmpBuf = { 0, 1, 0, 0, 0 } })
check("plain table arg reuses its slot", sc.claims, 1)

-- ---------------------------------------------------------------------------
print("\n=== spawn / set_persistent go through the same path ===")
-- ---------------------------------------------------------------------------

sc = newPool()
local out4 = newOut()
sc_lib.spawn(out4, {
    def = "sineSlider",
    args = { dur = 0.3, freqEnv = sc_lib.env({ x = { 0, 0.5 }, y = { 12500, 100 } }) },
})
local s_new = out4:find("/s_new$")
check("spawn emits /s_new", s_new ~= nil, true)
check("spawn wrote the pair", out4:setn_count(), 2)

local found_time, found_val = false, false
for i, a in ipairs(s_new.args) do
    if a == "freq_timeBuf" then found_time = true end
    if a == "freq_valBuf" then found_val = true end
end
check("s_new points at both buffers", found_time and found_val, true)

-- ---------------------------------------------------------------------------
print("\n=== voices are spawned into the voice group, never group 1 ===")
-- ---------------------------------------------------------------------------

-- /s_new args are { def, node_id, action, group, ... }, so [4] is the target.
-- Group 1 is where the SC boot script's persistent fx live and is exactly what
-- the app's startup /g_freeAll must not be pointed at.
check("spawn targets sc:voiceGroup()", s_new.args[4], 1500)

sc = newPool()
local outG = newOut()
sc_lib.spawn(outG, { def = "bufPlayer", args = { rate = 1.0 }, group = 77 })
check("explicit numeric group still wins", outG:find("/s_new$").args[4], 77)

sc = newPool()
sc.persistentID = function() return 5001, true end -- force the spawn branch
local outH = newOut()
sc_lib.spawn_persistent(outH, { key = "rev_send", def = "sineSlider",
    args = { amp = 0.1 } })
check("spawn_persistent targets the voice group too",
    outH:find("/s_new$").args[4], 1500)

-- set_persistent on a node that already owns its slots: buffers only, no /n_set
sc = newPool()
local outA = newOut()
sc_lib.set_persistent(outA, { node_id = 5001,
    args = { ampEnv = sc_lib.env({ x = { 0, 1 }, y = { 0, 1 } }) } })
check("first set_persistent emits /n_set", outA:find("/n_set$") ~= nil, true)

local outB = newOut()
sc_lib.set_persistent(outB, { node_id = 5001,
    args = { ampEnv = sc_lib.env({ x = { 0, 1 }, y = { 1, 0 } }) } })
check("repeat update rewrites buffers", outB:setn_count(), 2)
check("repeat update sends no /n_set", outB:find("/n_set$") == nil, true)

local outC = newOut()
sc_lib.set_persistent(outC, { node_id = 5001, args = { amp_offset = 0.5 } })
check("scalar-only update still emits /n_set", outC:find("/n_set$") ~= nil, true)

-- ---------------------------------------------------------------------------
print("\n=== a synth is not spawned without its buffers ===")
-- ---------------------------------------------------------------------------

-- A pool that refuses everything, as when the server is not up yet.
local DeadPool = {}
DeadPool.__index = DeadPool
local function deadPool()
    return setmetatable({ claims = 0, cleared = {}, released = {} }, DeadPool)
end
function DeadPool:poolBufferFor() return -1, false end
function DeadPool:configurePool() end
function DeadPool:nextID() return 4001 end
function DeadPool:persistentID() return 5002, true end
function DeadPool:clearPersistentID(k) table.insert(self.cleared, k) end
function DeadPool:voiceGroup() return 1500 end
function DeadPool:releaseNode(id) table.insert(self.released, id) end

sc = deadPool()
local outD = newOut()
local node = sc_lib.spawn(outD, {
    def = "sineSlider",
    args = { dur = 0.3, freqEnv = sc_lib.env({ x = { 0, 0.5 }, y = { 12500, 100 } }) },
})
check("spawn returns nil when a buffer cannot be resolved", node, nil)
check("no /s_new is emitted", outD:find("/s_new$"), nil)

-- Scalar-only spawns are unaffected: nothing needed a buffer.
sc = deadPool()
local outE = newOut()
local node2 = sc_lib.spawn(outE, { def = "bufPlayer", args = { rate = 1.0 } })
check("scalar-only spawn still works", node2 ~= nil, true)
check("scalar-only spawn emits /s_new", outE:find("/s_new$") ~= nil, true)

-- spawn_persistent must release the key it reserved, or the next call believes
-- the synth exists and downgrades to set_persistent against a missing node.
sc = deadPool()
local outF = newOut()
local pnode, isnew = sc_lib.spawn_persistent(outF, {
    key = "granu_1", def = "granubuf",
    args = { ampEnv = sc_lib.env({ x = { 0, 1 }, y = { 0, 1 } }) },
})
check("spawn_persistent returns nil when buffers fail", pnode, nil)
check("spawn_persistent emits no /s_new", outF:find("/s_new$"), nil)
check("spawn_persistent releases the reserved key", sc.cleared[1], "granu_1")
-- Nothing will ever send /n_end for a node that was never created, and a
-- persistent node is not Janitor-tracked, so the slots it claimed on the way to
-- failing would otherwise be held for the life of the process.
check("spawn_persistent releases the node's pool slots", sc.released[1], 5002)

sc = deadPool()
local outI = newOut()
sc_lib.spawn(outI, {
    def = "sineSlider",
    args = { freqEnv = sc_lib.env({ x = { 0, 1 }, y = { 1, 0 } }) },
})
check("spawn releases the node it allocated", sc.released[1], 4001)

-- A caller-supplied node_id is not ours to hand back.
sc = deadPool()
sc_lib.spawn(newOut(), {
    def = "sineSlider", node_id = 9001,
    args = { freqEnv = sc_lib.env({ x = { 0, 1 }, y = { 1, 0 } }) },
})
check("spawn does not release a caller-supplied node_id", #sc.released, 0)

-- ---------------------------------------------------------------------------
print("\n=== unknown persistent keys are reported, not acted on ===")
-- ---------------------------------------------------------------------------

-- persistentID(key, false) answers {-1, false} for a key it does not know. The
-- guards used to test the second return, which is false either way, so kill
-- sent /n_free -1 to the server.
local MissPool = {}
MissPool.__index = MissPool
local function missPool()
    return setmetatable({}, MissPool)
end
function MissPool:persistentID() return -1, false end
function MissPool:clearPersistentID() end
function MissPool:voiceGroup() return 1500 end
function MissPool:poolBufferFor() return -1, false end

sc = missPool()
local outJ = newOut()
sc_lib.kill(outJ, "granu_ghost")
check("kill on an unknown key emits no /n_free", outJ:find("/n_free$"), nil)

local outK = newOut()
local r = sc_lib.set_persistent(outK, { key = "granu_ghost", args = { amp = 1 } })
check("set_persistent on an unknown key returns nil", r, nil)
check("set_persistent on an unknown key emits no /n_set", outK:find("/n_set$"), nil)

-- The warning is per key, not per call -- these run inside per-contour loops at
-- frame rate, and an unthrottled print buries everything else.
local outL = newOut()
for _ = 1, 5 do sc_lib.set_persistent(outL, { key = "granu_ghost", args = { amp = 1 } }) end
check("repeat warnings for the same key are suppressed", outL:find("/n_set$"), nil)

-- ---------------------------------------------------------------------------
print("\n=== SynthDef argument checking ===")
-- ---------------------------------------------------------------------------

-- Capture printc output so the warnings can be asserted rather than eyeballed.
local warnings = {}
local real_printc = printc
printc = function(_, msg) warnings[#warnings + 1] = msg end
local function last_warning() return warnings[#warnings] end

sc_lib.set_synth_controls({
    sineSlider = {
        dur = {}, amp_offset = {}, freq_timeBuf = {}, freq_valBuf = {}, outAmpBuf = {},
    },
})

sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "sineSlider", args = { dur = 0.3, amp_offset = 0.5 } })
check("valid args produce no warning", #warnings, 0)

-- The real bug this exists for: an arg the SynthDef does not have.
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "sineSlider", args = { dur = 0.3, freqSlideBuf = { 1, 0 } } })
check("unknown arg warns", last_warning() ~= nil and
    last_warning():find("no arg 'freqSlideBuf'") ~= nil, true)
check("the warning lists what the synth does accept",
    last_warning():find("known: ") ~= nil, true)

-- Warn once per (def, arg), not per spawn: these run in per-contour loops.
warnings = {}
for _ = 1, 5 do
    sc = newPool()
    sc_lib.spawn(newOut(), { def = "sineSlider", args = { freqSlideBuf = { 1, 0 } } })
end
check("repeat offences warn only once", #warnings, 0)

-- env expansion happens first, so the check sees the real buffer names.
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "sineSlider",
    args = { freqEnv = sc_lib.env({ x = { 0, 1 }, y = { 1, 0 } }) } })
check("expanded env pairs are recognised", #warnings, 0)

sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "sineSlidr", args = { dur = 0.3 } })
check("misspelled SynthDef warns", last_warning() ~= nil and
    last_warning():find("no SynthDef 'sineSlidr'") ~= nil, true)

-- set_persistent is given a key, never a def -- but spawn_persistent recorded
-- which def that node is, so the update path is checked against the same synth.
sc = newPool()
sc.persistentID = function() return 5001, true end
warnings = {}
sc_lib.spawn_persistent(newOut(), { key = "s1", def = "sineSlider", args = { dur = 0.3 } })
check("spawn_persistent with valid args is quiet", #warnings, 0)

sc.persistentID = function() return 5001, false end   -- now it exists
sc_lib.set_persistent(newOut(), { key = "s1", args = { aOffset = 0.5 } })
check("set_persistent catches a bad arg via the remembered def",
    last_warning() ~= nil and last_warning():find("no arg 'aOffset'") ~= nil, true)

-- A node we never spawned (the static reverb, say) has no recorded def, and
-- that must mean "no check", not a warning.
warnings = {}
sc_lib.set_persistent(newOut(), { node_id = 2000, args = { anything = 1 } })
check("unknown node_id is not warned about", #warnings, 0)

-- Node IDs are recycled; a plain spawn onto a reused ID must drop the old def.
sc = newPool()
sc.nextID = function() return 5001 end
warnings = {}
sc_lib.spawn(newOut(), { def = "sineSlider", args = { dur = 0.1 } })
sc_lib.set_persistent(newOut(), { node_id = 5001, args = { aOffset = 0.5 } })
check("a recycled node ID drops the stale def", #warnings, 0)

-- ---------------------------------------------------------------------------
print("\n=== group targeting and node ordering ===")
-- ---------------------------------------------------------------------------

-- /s_new args are { def, node_id, action, target, ... } -- [3] is the add
-- action, [4] the target (a group ID, or a node ID for before=/after=).

sc = newPool()
warnings = {}
local outFx = newOut()
sc_lib.spawn(outFx, { def = "sineSlider", args = { dur = 0.3 }, group = "fx" })
check("group name resolves via sc:groupID", outFx:find("/s_new$").args[4], 1601)
check("a known group name warns nothing", #warnings, 0)

sc = newPool()
warnings = {}
local outUnknown = newOut()
sc_lib.spawn(outUnknown, { def = "sineSlider", args = { dur = 0.3 }, group = "bogus" })
check("an unknown group name falls back to the voice group", outUnknown:find("/s_new$").args[4], 1500)
check("and warns once", #warnings, 1)
check("the warning names the group", last_warning():find("bogus") ~= nil, true)

warnings = {}
for _ = 1, 3 do
    sc = newPool()
    sc_lib.spawn(newOut(), { def = "sineSlider", args = { dur = 0.3 }, group = "bogus" })
end
check("unknown-group warning repeats only once", #warnings, 0)

sc = newPool()
warnings = {}
local outB = newOut()
sc_lib.spawn(outB, { def = "sineSlider", args = { dur = 0.3 }, before = 900 })
local sB = outB:find("/s_new$")
check("before= sets add-action 2", sB.args[3], 2)
check("before= targets the given node", sB.args[4], 900)

local outA = newOut()
sc_lib.spawn(outA, { def = "sineSlider", args = { dur = 0.3 }, after = 900 })
check("after= sets add-action 3", outA:find("/s_new$").args[3], 3)

warnings = {}
local outBG = newOut()
sc_lib.spawn(outBG, { def = "sineSlider", args = { dur = 0.3 }, before = 900, group = "fx" })
check("before= wins over a group= given alongside it",
    outBG:find("/s_new$").args[4], 900)
check("and warns that group= was ignored",
    #warnings == 1 and last_warning():find("ignored") ~= nil, true)

-- An unresolvable before=/after= target has no safe fallback -- unlike an
-- unknown group name, this aborts the spawn rather than guessing a placement.
sc = missPool()
warnings = {}
local outMiss = newOut()
local nMiss = sc_lib.spawn(outMiss, { def = "sineSlider", args = { dur = 0.3 }, before = "ghost_target" })
check("an unresolvable before= aborts the spawn", nMiss, nil)
check("and emits no /s_new", outMiss:find("/s_new$"), nil)
check("and warns about the missing key", #warnings, 1)

sc = missPool()
warnings = {}
local nMiss2, isNewMiss2 = sc_lib.spawn_persistent(newOut(),
    { key = "s_before_test", def = "sineSlider", before = "ghost_target2" })
check("spawn_persistent aborts on an unresolvable before= too", nMiss2, nil)
check("and reports not-new", isNewMiss2, false)

-- M.order repositions an already-running node via /n_order: {action, target, node}.
sc = newPool()
local outO1 = newOut()
sc_lib.order(outO1, 5001, { before = 900 })
local o1 = outO1:find("/n_order$")
check("order emits /n_order", o1 ~= nil, true)
check("order before=: add-action 2", o1.args[1], 2)
check("order before=: target node", o1.args[2], 900)
check("order before=: the node being moved", o1.args[3], 5001)

local outO2 = newOut()
sc_lib.order(outO2, 5001, { after = 900 })
check("order after=: add-action 3", outO2:find("/n_order$").args[1], 3)

local outO3 = newOut()
sc_lib.order(outO3, 5001, { group = "fx" })
check("order group=: defaults to HEAD (action 0)", outO3:find("/n_order$").args[1], 0)
check("order group=: resolves the name", outO3:find("/n_order$").args[2], 1601)

local outO4 = newOut()
sc_lib.order(outO4, 5001, { group = "fx", tail = true })
check("order group= tail=true: TAIL (action 1)", outO4:find("/n_order$").args[1], 1)

local outO5 = newOut()
sc_lib.order(outO5, 5001, {})
check("order with none of before=/after=/group= sends nothing", outO5:find("/n_order$"), nil)

sc = missPool()
local outO6 = newOut()
sc_lib.order(outO6, "ghost_target3", { group = "fx" })
check("order on an unknown id emits nothing", outO6:find("/n_order$"), nil)

-- ---------------------------------------------------------------------------
print("\n=== phrase-param completeness ===")
-- ---------------------------------------------------------------------------
-- The mirror image of the above: an argument the SynthDef HAS and the cue never
-- sends. For a SeqLib phrase param that is not "leave it alone" -- ValBuf
-- defaults to 0, buffer 0 is the zeroed null buffer, so the value collapses to
-- the Offset default. Where that is also 0 the param is a hard zero, which into
-- a rate input is a frozen sample rather than a quiet sound.

local function three_param_manifest()
    sc_lib.set_synth_controls({
        noisy = {
            dur = { default = 1 }, loop = { default = 0 },
            -- scale 1 + offset 0: wants a buffer. Unset == hard zero.
            rate_offset = { default = 0 }, rate_scale = { default = 1 },
            rate_timeBuf = { default = 0 }, rate_valBuf = { default = 0 },
            -- scale 0: a deliberate constant. Unset is correct, stay quiet.
            cutoff_offset = { default = 18000 }, cutoff_scale = { default = 0 },
            cutoff_timeBuf = { default = 0 }, cutoff_valBuf = { default = 0 },
            -- scale 1 + non-zero offset: defensible, so no warning (describe
            -- still reports it as pinned).
            gain_offset = { default = 0.5 }, gain_scale = { default = 1 },
            gain_timeBuf = { default = 0 }, gain_valBuf = { default = 0 },
            -- Not a phrase family: the output routing map. Unsent means bufnum
            -- 0, the null buffer, so every send amplitude reads 0.
            outAmpBuf = { default = 0 },
            -- A non-zero default is a deliberate sentinel, not a null-buffer
            -- read, so it must not be counted as a problem.
            envBuf = { default = -1 },
        },
    })
end

-- Every spawn below carries outAmpBuf so that these assertions isolate the
-- phrase-param rule. Omitting it is its own defect, checked further down; a
-- test that tripped both would not say which rule it was measuring.
local AUX = { 1, 0, 0, 0, 0 }

three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = { dur = 0.1, outAmpBuf = AUX } })
check("an unset scale-1/offset-0 phrase param warns", last_warning() ~= nil and
    last_warning():find("'rate' is 0 for the whole phrase") ~= nil, true)
check("only the hard-zero param is reported", #warnings, 1)

-- An env silences it: that is the normal fix.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = {
    rateEnv = sc_lib.env({ x = { 0, 1 }, y = { 100, 4000 } }), outAmpBuf = AUX } })
check("supplying the env silences it", #warnings, 0)

-- So does an explicit offset, which is the "constant, on purpose" statement.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = { rate_offset = 4000, outAmpBuf = AUX } })
check("supplying an explicit offset silences it", #warnings, 0)

-- Once per (def, param): spawns happen in per-event loops.
three_param_manifest()
warnings = {}
for _ = 1, 5 do
    sc = newPool()
    sc_lib.spawn(newOut(), { def = "noisy", args = { dur = 0.1, outAmpBuf = AUX } })
end
check("the completeness warning repeats only once", #warnings, 1)

-- outAmpBuf unsent is unconditional silence -- ~synthOutputWrapper reads every
-- send amplitude from it, so bufnum 0 routes the voice to no bus at all. There
-- is no reading of that which makes sound, so it warns without being asked.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = { rate_offset = 4000 } })
check("a forgotten outAmpBuf warns at spawn", last_warning() ~= nil and
    last_warning():find("'outAmpBuf' was not sent") ~= nil, true)
check("and says the voice is routed nowhere",
    last_warning():find("routed nowhere") ~= nil, true)

three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy",
    args = { rate_offset = 4000, outAmpBuf = { 1, 0, 0, 0, 0 } } })
check("sending outAmpBuf silences that warning", #warnings, 0)

-- envBuf's default is -1, a sentinel meaning "no envelope", not a null-buffer
-- read. It must not warn even though it is an unsent buffer arg.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy",
    args = { rate_offset = 4000, outAmpBuf = { 1, 0, 0, 0, 0 } } })
check("a sentinel default does not warn",
    table.concat(warnings, "\n"):find("envBuf") == nil, true)

-- Once per (def, arg), like every other warning here.
three_param_manifest()
warnings = {}
for _ = 1, 5 do
    sc = newPool()
    sc_lib.spawn(newOut(), { def = "noisy", args = { rate_offset = 4000 } })
end
check("the outAmpBuf warning repeats only once", #warnings, 1)

-- Pinning a param to a constant while leaving its env in place is a debugging
-- technique, not a bug -- it is how you check whether the envelope was what you
-- were hearing. It must not warn; describe states it as a fact instead.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = {
    rate_scale = 0, rate_offset = 4000,
    rateEnv = sc_lib.env({ x = { 0, 1 }, y = { 100, 4000 } }),
    outAmpBuf = AUX,
}})
check("scale 0 with an env still sent does not warn", #warnings, 0)

three_param_manifest()
warnings = {}
sc_lib.describe("noisy", {
    rate_scale = 0, rate_offset = 4000,
    rateEnv = sc_lib.env({ x = { 0, 1 }, y = { 100, 4000 } }),
})
check("describe says the env is ignored",
    table.concat(warnings, "\n"):find("rate%s+constant 4000%s+%-%- env sent but IGNORED") ~= nil,
    true)

-- spawn_persistent is exempt: "spawn bare, then drive it with set_persistent"
-- is the whole pattern there, so warning would be crying wolf.
three_param_manifest()
sc = newPool()
sc.persistentID = function() return 5100, true end
warnings = {}
sc_lib.spawn_persistent(newOut(), { key = "p1", def = "noisy", args = { loop = 1 } })
check("spawn_persistent is not warned about", #warnings, 0)

-- describe() is the tool for that path, and for "why is this silent" generally.
three_param_manifest()
warnings = {}
sc_lib.describe("noisy", { dur = 0.1, gain_offset = nil })
local dump = table.concat(warnings, "\n")
check("describe reports the hard zero", dump:find("rate%s+HARD 0") ~= nil, true)
check("describe reports a scale-0 constant", dump:find("cutoff%s+constant 18000") ~= nil, true)
check("describe reports a pinned non-zero offset", dump:find("gain%s+pinned 0.5") ~= nil, true)
check("describe shows the driver line", dump:find("%[driver%].*dur 0.1") ~= nil, true)

three_param_manifest()
warnings = {}
sc_lib.describe("noisy", { rateEnv = sc_lib.env({ x = { 0, 1 }, y = { 100, 4000 } }) })
check("describe reports an env with its range",
    table.concat(warnings, "\n"):find("rate%s+env 2 pts, y 100..4000") ~= nil, true)

-- A control that is neither a phrase family, a buffer arg nor a driver scalar
-- still has to be listed. It cannot fail the null-buffer way, so it is never
-- counted as a problem -- but a param describe stays silent about reads as a
-- param the SynthDef does not have, which is how a newly added arg looks
-- exactly like a manifest that has not been regenerated.
sc_lib.set_synth_controls({
    noisy = {
        dur = { default = 1 }, loop = { default = 0 },
        rate_offset = { default = 0 }, rate_scale = { default = 0 },
        rate_timeBuf = { default = 0 }, rate_valBuf = { default = 0 },
        rate_interp = { default = 1 },
        outAmpBuf = { default = 0 },
        t_trig = { default = 1 },
        henon_freq_mode = { default = 0 },
    },
})
warnings = {}
local n_plain = sc_lib.describe("noisy", { henon_freq_mode = 2, outAmpBuf = AUX })
local plain = table.concat(warnings, "\n")
check("describe lists a plain control that was sent",
    plain:find("henon_freq_mode%s+sent 2") ~= nil, true)
check("and one left at its default", plain:find("t_trig%s+default 1") ~= nil, true)
check("a plain control is never a problem", n_plain, 0)
-- The family's own line already reports all five of its members, and the
-- driver line reports dur/loop, so neither may reappear as a plain control.
check("family members are not listed twice", plain:find("rate_interp") == nil, true)
check("driver scalars are not listed twice", plain:find("loop%s+default") == nil, true)

-- A def with no phrase params at all used to describe as a bare driver line.
sc_lib.set_synth_controls({
    reverb = { roomSize = { default = 0.85 }, mix = { default = 1 } },
})
warnings = {}
sc_lib.describe("reverb", { mix = 0.3 })
local rv = table.concat(warnings, "\n")
check("a def with no phrase params still describes",
    rv:find("roomSize%s+default 0.85") ~= nil and rv:find("mix%s+sent 0.3") ~= nil, true)

warnings = {}
sc_lib.describe("nosiy", {})
check("describe warns on a misspelled def", last_warning() ~= nil and
    last_warning():find("no SynthDef 'nosiy'") ~= nil, true)

-- The shape actually used at a call site: hand it the same table as spawn, so
-- the def name is not written twice and cannot drift.
three_param_manifest()
warnings = {}
local complete = {
    def = "noisy",
    args = {
        rateEnv = sc_lib.env({ x = { 0, 1 }, y = { 100, 4000 } }),
        outAmpBuf = { 1, 0, 0, 0, 0 },
    },
}
local n_problems = sc_lib.describe(complete)
check("describe accepts the spawn params table", n_problems, 0)
check("a complete spawn reports nothing missing",
    table.concat(warnings, "\n"):find("nothing missing") ~= nil, true)
check("a sent buffer arg is shown with its length",
    table.concat(warnings, "\n"):find("outAmpBuf%s+sent %(5 vals%)") ~= nil, true)

-- outAmpBuf is the other way a spawn goes silent while looking complete:
-- unsent, it reads buffer 0 and every send amplitude is 0.
three_param_manifest()
warnings = {}
complete.args.outAmpBuf = nil
check("a forgotten outAmpBuf counts as a problem", sc_lib.describe(complete), 1)
local dump2 = table.concat(warnings, "\n")
check("and says why", dump2:find("outAmpBuf%s+NOT SENT.*routed nowhere") ~= nil, true)
check("the verdict line counts it", dump2:find("1 thing will be silent") ~= nil, true)

-- A non-zero default is a sentinel, not a null-buffer read.
check("a sentinel default is not a problem", dump2:find("envBuf%s+not sent, default %-1") ~= nil, true)

-- Both defects at once, to check the plural and the count.
three_param_manifest()
warnings = {}
check("problems accumulate", sc_lib.describe({ def = "noisy", args = {} }), 2)
check("the verdict pluralises",
    table.concat(warnings, "\n"):find("2 things will be silent") ~= nil, true)

-- No manifest must mean no checking, not an error -- a fresh checkout has none.
sc_lib.set_synth_controls(nil)
sc = newPool()
warnings = {}
local n = sc_lib.spawn(newOut(), { def = "anything", args = { whatever = 1 } })
check("without a manifest, spawn still works", n ~= nil, true)

printc = real_printc

-- ---------------------------------------------------------------------------
print("")
if fails > 0 then
    print(string.format("FAILED: %d assertion(s)", fails))
    os.exit(1)
end
print("all sc env/pool tests passed")
