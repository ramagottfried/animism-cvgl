-- The fixtures spawn made-up SynthDef names, which the generated SynthDefName
-- alias (loaded by the root .luarc.json) rightly does not list.
---@diagnostic disable: assign-type-mismatch
-- The fake pools stand in for the global `sc` (typed as cvgl.SuperColliderManager so
-- lib code keeps the real type) but carry test-only fields and get methods swapped.
---@diagnostic disable: undefined-field, inject-field, duplicate-set-field
--[[ Standalone regression tests for lib.sc's Phrase (offset/scale + optional
breakpoint envelope), sc_lib.phrase, and the single buffer-pooling choke
point. Not wired into the C++ cvgl_tests binary -- run it directly from the
repo root:

  luajit servers/tests/lua/test_sc_lib.lua

The engine globals (`sc`, `printc`) and the MapOSC output bundle are stubbed,
so this exercises the Lua logic only. What the SERVER does with the resulting
buffers is measured separately in tests/sc/ -- in particular that an x table
reaching past max phase is what stops IndexInBetween scanning into stale
frames (tests/sc/test_index_in_between.scd).

Exits non-zero if any assertion fails. ]]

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
---@return cvgl.SuperColliderManager
local function newPool()
    return setmetatable({ slots = {}, next_id = 100, claims = 0,
        released = {}, chain_slots = {}, chain_next = 0 }, FakePool)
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
function FakePool:releaseNode(id)
    table.insert(self.released, id)
    self:freeChainBuses(id)
end

-- Fake chain-bus pool: width-aware first fit over a per-channel occupancy
-- array, as the C++ side. `chain_channels` is small enough to exhaust.
FakePool.chain_base = 200
FakePool.chain_channels = 64
local function chain_state(self)
    if not self.chain_used then
        self.chain_used = {}
        for c = 1, self.chain_channels do self.chain_used[c] = false end
    end
    return self.chain_used
end
function FakePool:poolChainBusFor(node_id, arg_name, width)
    local used = chain_state(self)
    local key = tostring(node_id) .. "/" .. arg_name
    local claim = self.chain_slots[key]
    if claim then
        if claim.width ~= width then return -1, false end
        return self.chain_base + claim.start, false
    end
    if not width or width < 1 then return -1, false end
    local run = 0
    for c = 1, self.chain_channels do
        run = used[c] and 0 or run + 1
        if run == width then
            local start = c - width
            for k = start + 1, c do used[k] = true end
            self.chain_slots[key] = { start = start, width = width, node = node_id }
            self.chain_next = self.chain_next + 1
            return self.chain_base + start, true
        end
    end
    return -1, false
end
function FakePool:chainBusPool()
    local used = chain_state(self)
    local in_use, run, largest = 0, 0, 0
    for c = 1, self.chain_channels do
        if used[c] then in_use = in_use + 1; run = 0
        else run = run + 1; if run > largest then largest = run end end
    end
    return self.chain_channels, in_use, largest
end
-- What the app does on a chain's /n_end (and for an abandoned spawn).
function FakePool:freeChainBuses(node_id)
    local used = chain_state(self)
    for key, c in pairs(self.chain_slots) do
        if c.node == node_id then
            for k = c.start + 1, c.start + c.width do used[k] = false end
            self.chain_slots[key] = nil
            self.chain_next = self.chain_next - 1
        end
    end
end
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
print("=== param construction: the four shapes + passthrough ===")
-- ---------------------------------------------------------------------------

-- 1. A number -> a pure constant, no buffer.
local const = sc_lib.phrase(10000)
check("number -> offset", const.offset, 10000)
check("number -> scale 0", const.scale, 0)
check("number -> no envelope", const.env, nil)

-- 2. A table with offset/scale/interp and no x/y shape.
local plain = sc_lib.phrase({ offset = 500, scale = 2, interp = 0 })
check("plain: offset", plain.offset, 500)
check("plain: scale", plain.scale, 2)
check("plain: interp", plain.interp, 0)
check("plain: scale defaults to 0 when omitted", sc_lib.phrase({}).scale, 0)

-- 3. x/y parallel arrays -- offset/scale default to 0/1 (modulation around a base).
local e1 = sc_lib.phrase({ x = { 0, 0.5, 1.0 }, y = { 0.7, 0.5, 0.0 } })
check("parallel arrays: x", arr(e1.env.x), "0,0.5,1")
check("parallel arrays: y", arr(e1.env.y), "0.7,0.5,0")
check("envelope: offset defaults to 0", e1.offset, 0)
check("envelope: scale defaults to 1", e1.scale, 1)
check("is_phrase", sc_lib.is_phrase(e1), true)

-- time/val aliases for x/y.
local ealias = sc_lib.phrase({ time = { 0, 1 }, val = { 10, 20 } })
check("time/val aliases: x", arr(ealias.env.x), "0,1")
check("time/val aliases: y", arr(ealias.env.y), "10,20")

-- a list of {phase, value} pairs.
local e2 = sc_lib.phrase({ { 0, 0.7 }, { 0.5, 0.5 }, { 1.0, 0.0 } })
check("pair list: x", arr(e2.env.x), "0,0.5,1")
check("pair list: y", arr(e2.env.y), "0.7,0.5,0")

-- offset/scale given alongside x/y override the envelope defaults (modulation
-- depth around a base, not full-range replacement).
local depth = sc_lib.phrase({ offset = 500, scale = 50, x = { 0, 1 }, y = { 0, 1 } })
check("offset/scale alongside x/y override the envelope defaults: offset", depth.offset, 500)
check("offset/scale alongside x/y override the envelope defaults: scale", depth.scale, 50)

-- 5. Passthrough, and an existing Phrase's raw .env handed back in (case 5).
check("param of a param is a no-op", sc_lib.phrase(e1) == e1, true)
local rewrapped = sc_lib.phrase(e1.env)
check("wrapping an existing .env behaves like case 4: x", arr(rewrapped.env.x), "0,0.5,1")
check("wrapping an existing .env behaves like case 4: y", arr(rewrapped.env.y), "0.7,0.5,0")

-- vector.lua's metatable is what makes bulk manipulation work with no new API
local e3 = sc_lib.phrase({ x = { 0, 1 }, y = { 1, 2 } })
e3.env.y = e3.env.y * 0.5
check("y scales elementwise via lib.vector", arr(e3.env.y), "0.5,1")
e3.env.y = e3.env.y + 1
check("y offsets elementwise via lib.vector", arr(e3.env.y), "1.5,2")

-- ---------------------------------------------------------------------------
print("\n=== expansion and the end mark ===")
-- ---------------------------------------------------------------------------

local short = sc_lib.phrase({ x = { 0.0, 0.5 }, y = { 12500, 100 } })
local ex = short:expand("freqEnv")
check("expands to offset", ex.offset, 0)
check("expands to scale", ex.scale, 1)
check("expands to xBuf", ex.xBuf ~= nil, true)
check("expands to yBuf", ex.yBuf ~= nil, true)
check("no interp key when interp was not given", ex.interp, nil)
check("x gains the end mark after its last point", arr(ex.xBuf), "0,0.5,-1")
check("y is sent as given -- the end mark has no counterpart", arr(ex.yBuf), "12500,100")
check("x is one longer than y", #ex.xBuf == #ex.yBuf + 1, true)

local withInterp = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 }, interp = 0 })
check("interp key present when given", withInterp:expand("a").interp, 0)

-- A constant Phrase (no envelope) still expands offset/scale, and nothing else.
local constEx = sc_lib.phrase(10000):expand("downSamp")
check("constant expands offset", constEx.offset, 10000)
check("constant expands scale", constEx.scale, 0)
check("constant has no xBuf/yBuf", constEx.xBuf, nil)

local reaching = sc_lib.phrase({ x = { 0.0, 0.5, 1.0 }, y = { 0.7, 0.5, 0.0 } })
local ex2 = reaching:expand("ampEnv")
check("x reaching 1.0 still gets the end mark", arr(ex2.xBuf),
    "0,0.5,1,-1")

-- PhraseLookup reads a decrease in x as the end of the table, so an x that
-- decreases anywhere would play truncated with no report a cue could see.
-- expand() refuses it. Equal x is a step and stays legal.
local stepped = sc_lib.phrase({ x = { 0, 0.5, 0.5, 1 }, y = { 0, 0, 1, 1 } })
check("equal adjacent x (a step) is allowed",
    arr(stepped:expand("aEnv").xBuf), "0,0.5,0.5,1,-1")
local decreasing = sc_lib.phrase({ x = { 0, 0.6, 0.4, 1 }, y = { 0, 1, 1, 0 } })
local ok_dec, err_dec = pcall(function() return decreasing:expand("aEnv") end)
check("a decrease in x is an error", ok_dec, false)
check("...naming the param and the two points",
    tostring(err_dec):find("'aEnv'.*x%[3%] = 0%.4 < x%[2%] = 0%.6") ~= nil, true)
local negative = sc_lib.phrase({ x = { -0.1, 1 }, y = { 0, 1 } })
local ok_neg, err_neg = pcall(function() return negative:expand("aEnv") end)
check("a negative first x is an error", ok_neg, false)
check("...saying x is a phase", tostring(err_neg):find("phase") ~= nil, true)

check("the args key names no control: any key expands to the same names",
    short:expand("freq").xBuf ~= nil and short:expand("whatever").xBuf ~= nil, true)

local named = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 } },
    { time_key = "envX", val_key = "envY" })
local exn = named:expand("anything")
check("explicit key override (non-conforming synths)",
    (exn.envX ~= nil and exn.envY ~= nil), true)

-- opts.interp fills in when the spec (e.g. a plain {x=, y=} table from
-- Sequence:toXY, which has no opinion on playback interpolation) carries none.
local optInterp = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 } }, { interp = 0 })
check("opts.interp fills in when spec has none", optInterp:expand("a").interp, 0)
local specWins = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 }, interp = 1 }, { interp = 0 })
check("spec.interp wins over opts.interp", specWins:expand("a").interp, 1)
local constOptInterp = sc_lib.phrase({ offset = 5 }, { interp = 0 })
check("opts.interp also fills in on the constant (no-envelope) shape",
    constOptInterp:expand("a").interp, 0)

-- The end mark must NOT be added at construction, or manipulating x would
-- rescale it -- and the ordering check has to see the manipulated x too.
local manip = sc_lib.phrase({ x = { 0, 1.0 }, y = { 0, 1 } })
check("construction does not add the end mark", arr(manip.env.x), "0,1")
manip.env.x = manip.env.x * 0.5
check("x can be scaled freely", arr(manip.env.x), "0,0.5")
check("end mark applied after manipulation",
    arr(manip:expand("aEnv").xBuf), "0,0.5,-1")
manip.env.x = manip.env.x * -1
local ok_manip = pcall(function() return manip:expand("aEnv") end)
check("ordering is checked on the manipulated x", ok_manip, false)

-- ---------------------------------------------------------------------------
print("\n=== resample/reverse (curves baked client-side) ===")
-- ---------------------------------------------------------------------------

local ramp = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 } })
local lin = ramp:resample(5)
check("resample point count", #lin.env.x, 5)
check("resample keeps endpoints", lin.env.y[1] .. "," .. lin.env.y[5], "0,1")
check("linear resample is linear at the midpoint", string.format("%g", lin.env.y[3]), "0.5")

local eased = ramp:resample(5, function(p) return p * p end)
check("easing bends the curve at the midpoint", string.format("%g", eased.env.y[3]), "0.25")
check("easing keeps endpoints", eased.env.y[1] .. "," .. eased.env.y[5], "0,1")

check("reverse mirrors y",
    arr(sc_lib.phrase({ x = { 0, 0.5, 1 }, y = { 1, 2, 3 } }):reverse().env.y), "3,2,1")

-- resample/reverse on a Phrase with no envelope is a real misuse (resampling a
-- constant) and must error clearly, not silently no-op.
local resample_ok, resample_err = pcall(function() return sc_lib.phrase(10000):resample(5) end)
check("resample on a constant Phrase errors", resample_ok, false)
check("resample error names the cause", tostring(resample_err):find("no envelope") ~= nil, true)

local reverse_ok = pcall(function() return sc_lib.phrase({ offset = 1, scale = 0 }):reverse() end)
check("reverse on a constant Phrase errors", reverse_ok, false)

-- ---------------------------------------------------------------------------
print("\n=== pooling: one slot per (node, arg), rewritten in place ===")
-- ---------------------------------------------------------------------------

sc = newPool()
local out = newOut()

local args1 = sc_lib.resolve_args(out, 4001, {
    val = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 } }),
    freq = 440,
})
check("scalar args pass through", args1.freq, 440)
check("both halves of the pair are pointed at",
    (args1.xBuf ~= nil and args1.yBuf ~= nil), true)
check("one env writes two buffers", out:setn_count(), 2)
check("two slots claimed", sc.claims, 2)

-- Second update to the SAME node: rewrite in place, claim nothing new, and
-- do not re-point the synth (the bufnum has not changed).
local out2 = newOut()
local args2 = sc_lib.resolve_args(out2, 4001, {
    val = sc_lib.phrase({ x = { 0, 1 }, y = { 1, 0 } }),
})
check("re-update writes the buffers again", out2:setn_count(), 2)
check("re-update claims no new slots", sc.claims, 2)
-- offset/scale are unconditional parts of a Phrase's expansion (they are the
-- param's real value, not a buffer pointer), so they ARE resent every time;
-- only the bufnums (already-owned slots) are omitted.
check("re-update resends offset/scale, not new bufnums",
    args2.offset == 0 and args2.scale == 1
        and args2.xBuf == nil and args2.yBuf == nil, true)

-- A different node gets its own slots.
sc_lib.resolve_args(newOut(), 4002, {
    val = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 } }),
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
print("\n=== array-part splicing in resolve_args ===")
-- ---------------------------------------------------------------------------

-- A flat arg-map sits in the ARRAY part of args, spliced together with
-- plain scalar/buffer keys given the normal way.
sc = newPool()
local outSplice = newOut()
local spliced = sc_lib.resolve_args(outSplice, 4001, {
    { dur = 0.3, offset = 10000, scale = 0 },
    henonFreq_mode = 1,
    outAmpBuf = { 1, 0, 0, 0, 0 },
})
check("splicing: the array-part source's keys land in the result", spliced.dur, 0.3)
check("splicing: a param's expanded keys land too", spliced.offset, 10000)
check("splicing: the string-keyed part of args lands alongside it",
    spliced.henonFreq_mode == 1 and spliced.outAmpBuf ~= nil, true)

-- Two array-part sources agreeing to disagree on the same key: first wins, warned once.
warnings = {}
local real_printc_splice = printc
printc = function(_, msg) warnings[#warnings + 1] = msg end
sc = newPool()
local collided = sc_lib.resolve_args(newOut(), 4002, {
    { dur = 0.3 },
    { dur = 0.5 },
})
check("splicing collision: the first source's value wins", collided.dur, 0.3)
check("splicing collision: warns once", #warnings, 1)
check("splicing collision: names the key", warnings[1]:find("'dur'") ~= nil, true)

-- Not per call: this can run at frame rate.
warnings = {}
for _ = 1, 5 do
    sc = newPool()
    sc_lib.resolve_args(newOut(), 4003, { { dur = 0.3 }, { dur = 0.5 } })
end
check("splicing collision: repeat warnings for the same key are suppressed", #warnings, 0)
printc = real_printc_splice

-- ---------------------------------------------------------------------------
print("\n=== spawn / set go through the same path ===")
-- ---------------------------------------------------------------------------

sc = newPool()
local out4 = newOut()
sc_lib.spawn(out4, {
    def = "sineSlider",
    args = { dur = 0.3, val = sc_lib.phrase({ x = { 0, 0.5 }, y = { 12500, 100 } }) },
})
local s_new = out4:find("/s_new$")
check("spawn emits /s_new", s_new ~= nil, true)
check("spawn wrote the pair", out4:setn_count(), 2)

local found_time, found_val = false, false
for i, a in ipairs(s_new.args) do
    if a == "xBuf" then found_time = true end
    if a == "yBuf" then found_val = true end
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

-- set on a node that already owns its slots: still emits /n_set,
-- because offset/scale are unconditional parts of a Phrase's expansion (its
-- real value, not a buffer pointer) -- only the bufnums are the already-owned
-- slots that get omitted.
sc = newPool()
local outA = newOut()
sc_lib.set(outA, 5001, { val = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 } }) })
check("first set emits /n_set", outA:find("/n_set$") ~= nil, true)

local outB = newOut()
sc_lib.set(outB, 5001, { val = sc_lib.phrase({ x = { 0, 1 }, y = { 1, 0 } }) })
check("repeat update rewrites buffers", outB:setn_count(), 2)
check("repeat update still resends offset/scale via /n_set", outB:find("/n_set$") ~= nil, true)

local outC = newOut()
sc_lib.set(outC, 5001, { offset = 0.5 })
check("scalar-only update still emits /n_set", outC:find("/n_set$") ~= nil, true)

-- ---------------------------------------------------------------------------
print("\n=== a synth is not spawned without its buffers ===")
-- ---------------------------------------------------------------------------

-- A pool that refuses everything, as when the server is not up yet.
local DeadPool = {}
DeadPool.__index = DeadPool
---@return cvgl.SuperColliderManager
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
    args = { dur = 0.3, val = sc_lib.phrase({ x = { 0, 0.5 }, y = { 12500, 100 } }) },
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
-- the synth exists and downgrades to set against a missing node.
sc = deadPool()
local outF = newOut()
local pnode, isnew = sc_lib.spawn_persistent(outF, {
    key = "granu_1", def = "granubuf",
    args = { val = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 } }) },
})
check("spawn_persistent returns nil when buffers fail", pnode, nil)
check("spawn_persistent emits no /s_new", outF:find("/s_new$"), nil)
check("spawn_persistent releases the reserved key", sc.cleared[1], "granu_1")
-- Nothing will ever send /n_end for a node that was never created, and the
-- leak sweep reclaims only when the server is nearly empty, so the slots it claimed on the way to
-- failing would otherwise be held for the life of the process.
check("spawn_persistent releases the node's pool slots", sc.released[1], 5002)

sc = deadPool()
local outI = newOut()
sc_lib.spawn(outI, {
    def = "sineSlider",
    args = { val = sc_lib.phrase({ x = { 0, 1 }, y = { 1, 0 } }) },
})
check("spawn releases the node it allocated", sc.released[1], 4001)

-- A caller-supplied node_id is not ours to hand back.
sc = deadPool()
sc_lib.spawn(newOut(), {
    def = "sineSlider", node_id = 9001,
    args = { val = sc_lib.phrase({ x = { 0, 1 }, y = { 1, 0 } }) },
})
check("spawn does not release a caller-supplied node_id", #sc.released, 0)

-- ---------------------------------------------------------------------------
print("\n=== unknown persistent keys are reported, not acted on ===")
-- ---------------------------------------------------------------------------

-- persistentID(key, false) answers {-1, false} for a key it does not know. The
-- guards must test the id, not the second return (false either way), or kill
-- sends /n_free -1 to the server.
local MissPool = {}
MissPool.__index = MissPool
---@return cvgl.SuperColliderManager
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
local r = sc_lib.set(outK, "granu_ghost", { amp = 1 })
check("set on an unknown key returns nil", r, nil)
check("set on an unknown key emits no /n_set", outK:find("/n_set$"), nil)

-- The warning is per key, not per call -- these run inside per-contour loops at
-- frame rate, and an unthrottled print buries everything else.
local outL = newOut()
for _ = 1, 5 do sc_lib.set(outL, "granu_ghost", { amp = 1 }) end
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
        dur = {}, amp = {},
        offset = {}, scale = {}, xBuf = {}, yBuf = {},
        outAmpBuf = {},
    },
})

sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "sineSlider", args = { dur = 0.3, amp = 0.5 } })
check("valid args produce no warning", #warnings, 0)

-- An arg the SynthDef does not have.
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
    args = { val = sc_lib.phrase({ x = { 0, 1 }, y = { 1, 0 } }) } })
check("expanded env pairs are recognised", #warnings, 0)

sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "sineSlidr", args = { dur = 0.3 } })
check("misspelled SynthDef warns", last_warning() ~= nil and
    last_warning():find("no SynthDef 'sineSlidr'") ~= nil, true)

-- set is given a key, never a def -- but spawn_persistent recorded
-- which def that node is, so the update path is checked against the same synth.
sc = newPool()
sc.persistentID = function() return 5001, true end
warnings = {}
sc_lib.spawn_persistent(newOut(), { key = "s1", def = "sineSlider", args = { dur = 0.3 } })
check("spawn_persistent with valid args is quiet", #warnings, 0)

sc.persistentID = function() return 5001, false end   -- now it exists
sc_lib.set(newOut(), "s1", { aOffset = 0.5 })
check("set catches a bad arg via the remembered def",
    last_warning() ~= nil and last_warning():find("no arg 'aOffset'") ~= nil, true)

-- A node we never spawned (the static reverb, say) has no recorded def, and
-- that must mean "no check", not a warning.
warnings = {}
sc_lib.set(newOut(), 2000, { anything = 1 })
check("unknown node_id is not warned about", #warnings, 0)

-- Node IDs are recycled; a plain spawn onto a reused ID must drop the old def.
sc = newPool()
sc.nextID = function() return 5001 end
warnings = {}
sc_lib.spawn(newOut(), { def = "sineSlider", args = { dur = 0.1 } })
sc_lib.set(newOut(), 5001, { aOffset = 0.5 })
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
-- sends. For the phrase def's curve that is not "leave it alone" -- yBuf
-- defaults to 0, buffer 0 is the zeroed null buffer, so the value collapses to
-- the offset default. Where that is also 0 the param is a hard zero, which into
-- a rate input is a frozen sample rather than a quiet sound.

-- The phrase def has ONE curve family (offset/scale/xBuf/yBuf), so the three
-- shapes are three manifests: the default is scale 1 + offset 0 (wants a buffer;
-- unset == hard zero), (18000, 0) is a deliberate constant (unset is correct,
-- stay quiet) and (0.5, 1) is defensible (no warning; describe reports it pinned).
local function three_param_manifest(offset, scale)
    sc_lib.set_synth_controls({
        noisy = {
            dur = { default = 1 }, loop = { default = 0 },
            offset = { default = offset or 0 }, scale = { default = scale or 1 },
            xBuf = { default = 0 }, yBuf = { default = 0 },
            -- Not a phrase family: the input gain vector. Unsent means bufnum
            -- 0, the null buffer, so every input gain reads 0 (SILENT_BUF in
            -- sc.lua carries the message for this one name).
            bufNum = { default = 0 },
            -- A non-zero default is a deliberate sentinel, not a null-buffer
            -- read, so it must not be counted as a problem.
            envBuf = { default = -1 },
        },
    })
end

-- Every spawn below carries bufNum so that these assertions isolate the
-- phrase-param rule. Omitting it is its own defect, checked further down; a
-- test that tripped both would not say which rule it was measuring.
local AUX = { 1, 0, 0, 0, 0 }

three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = { dur = 0.1, bufNum = AUX } })
check("an unset scale-1/offset-0 phrase param warns", last_warning() ~= nil and
    last_warning():find("the curve is 0 for the whole phrase") ~= nil, true)
check("it is reported once", #warnings, 1)

-- An env silences it: that is the normal fix.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = {
    val = sc_lib.phrase({ x = { 0, 1 }, y = { 100, 4000 } }), bufNum = AUX } })
check("supplying the env silences it", #warnings, 0)

-- So does an explicit offset, which is the "constant, on purpose" statement.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = { offset = 4000, bufNum = AUX } })
check("supplying an explicit offset silences it", #warnings, 0)

-- Once per (def, param): spawns happen in per-event loops.
three_param_manifest()
warnings = {}
for _ = 1, 5 do
    sc = newPool()
    sc_lib.spawn(newOut(), { def = "noisy", args = { dur = 0.1, bufNum = AUX } })
end
check("the completeness warning repeats only once", #warnings, 1)

-- A buffer arg unsent reads bufnum 0, the null buffer: unconditional silence or
-- zeros. There is no reading of that which makes sound, so it warns without
-- being asked. (`bufNum` stands in for any such arg; the real input-gain buffer
-- is gone.)
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = { offset = 4000 } })
check("a forgotten bufNum warns at spawn", last_warning() ~= nil and
    last_warning():find("'bufNum' was not sent") ~= nil, true)

three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy",
    args = { offset = 4000, bufNum = { 1, 0, 0, 0, 0 } } })
check("sending bufNum silences that warning", #warnings, 0)

-- envBuf's default is -1, a sentinel meaning "no envelope", not a null-buffer
-- read. It must not warn even though it is an unsent buffer arg.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy",
    args = { offset = 4000, bufNum = { 1, 0, 0, 0, 0 } } })
check("a sentinel default does not warn",
    table.concat(warnings, "\n"):find("envBuf") == nil, true)

-- Once per (def, arg), like every other warning here.
three_param_manifest()
warnings = {}
for _ = 1, 5 do
    sc = newPool()
    sc_lib.spawn(newOut(), { def = "noisy", args = { offset = 4000 } })
end
check("the bufNum warning repeats only once", #warnings, 1)

-- Pinning a param to a constant while leaving its env in place is a debugging
-- technique, not a bug -- it is how you check whether the envelope was what you
-- were hearing. It must not warn; describe states it as a fact instead.
-- offset/scale fold INTO the Phrase itself here (not sent as separate hand-
-- written keys alongside it) -- that is the whole point of the merge: one
-- Phrase is the complete state for a param, not offset/scale plus an
-- independently-sourced env that could disagree about which one wins.
three_param_manifest()
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = {
    val = sc_lib.phrase({ offset = 4000, scale = 0, x = { 0, 1 }, y = { 100, 4000 } }),
    bufNum = AUX,
}})
check("scale 0 with an env still sent does not warn", #warnings, 0)

three_param_manifest()
warnings = {}
sc_lib.describe("noisy", {
    val = sc_lib.phrase({ offset = 4000, scale = 0, x = { 0, 1 }, y = { 100, 4000 } }),
})
check("describe says the env is ignored",
    table.concat(warnings, "\n"):find("val%s+constant 4000%s+%-%- env sent but IGNORED") ~= nil,
    true)

-- spawn_persistent is exempt: "spawn bare, then drive it with set"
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
sc_lib.describe("noisy", { dur = 0.1 })
local dump = table.concat(warnings, "\n")
check("describe reports the hard zero", dump:find("val%s+HARD 0") ~= nil, true)
check("describe shows the driver line", dump:find("%[driver%].*dur 0.1") ~= nil, true)

three_param_manifest(18000, 0)
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = { dur = 0.1, bufNum = AUX } })
check("a scale-0 constant does not warn", #warnings, 0)
sc_lib.describe("noisy", { dur = 0.1 })
check("describe reports a scale-0 constant",
    table.concat(warnings, "\n"):find("val%s+constant 18000") ~= nil, true)

three_param_manifest(0.5, 1)
sc = newPool()
warnings = {}
sc_lib.spawn(newOut(), { def = "noisy", args = { dur = 0.1, bufNum = AUX } })
check("a pinned non-zero offset does not warn", #warnings, 0)
sc_lib.describe("noisy", { dur = 0.1 })
check("describe reports a pinned non-zero offset",
    table.concat(warnings, "\n"):find("val%s+pinned 0.5") ~= nil, true)

three_param_manifest()
warnings = {}
sc_lib.describe("noisy", { val = sc_lib.phrase({ x = { 0, 1 }, y = { 100, 4000 } }) })
-- 2 pts: the end mark expand() appends to x has no y, so describe counts
-- the points the cue wrote.
check("describe reports an env with its range",
    table.concat(warnings, "\n"):find("val%s+env 2 pts, y 100..4000") ~= nil, true)

-- A control that is neither a phrase family, a buffer arg nor a driver scalar
-- still has to be listed. It cannot fail the null-buffer way, so it is never
-- counted as a problem -- but a param describe stays silent about reads as a
-- param the SynthDef does not have, which is how a newly added arg looks
-- exactly like a manifest that has not been regenerated.
sc_lib.set_synth_controls({
    noisy = {
        dur = { default = 1 }, loop = { default = 0 },
        offset = { default = 0 }, scale = { default = 0 },
        xBuf = { default = 0 }, yBuf = { default = 0 },
        interp = { default = 1 },
        bufNum = { default = 0 },
        t_trig = { default = 1 },
        henon_freq_mode = { default = 0 },
    },
})
warnings = {}
local n_plain = sc_lib.describe("noisy", { henon_freq_mode = 2, bufNum = AUX })
local plain = table.concat(warnings, "\n")
check("describe lists a plain control that was sent",
    plain:find("henon_freq_mode%s+sent 2") ~= nil, true)
check("and one left at its default", plain:find("t_trig%s+default 1") ~= nil, true)
check("a plain control is never a problem", n_plain, 0)
-- The family's own line already reports all its members, and the
-- driver line reports dur/loop, so neither may reappear as a plain control.
check("family members are not listed twice", plain:find("interp") == nil, true)
check("driver scalars are not listed twice", plain:find("loop%s+default") == nil, true)

-- A def with no phrase params at all still describes each of its params.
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
        val = sc_lib.phrase({ x = { 0, 1 }, y = { 100, 4000 } }),
        bufNum = { 1, 0, 0, 0, 0 },
    },
}
local n_problems = sc_lib.describe(complete)
check("describe accepts the spawn params table", n_problems, 0)
check("a complete spawn reports nothing missing",
    table.concat(warnings, "\n"):find("nothing missing") ~= nil, true)
check("a sent buffer arg is shown with its length",
    table.concat(warnings, "\n"):find("bufNum%s+sent %(5 vals%)") ~= nil, true)

-- bufNum is the other way a spawn goes silent while looking complete:
-- unsent, it reads buffer 0 and every input gain is 0 (the reader hears silence).
three_param_manifest()
warnings = {}
complete.args.bufNum = nil
check("a forgotten bufNum counts as a problem", sc_lib.describe(complete), 1)
local dump2 = table.concat(warnings, "\n")
check("and says why", dump2:find("bufNum%s+NOT SENT") ~= nil, true)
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
print("=== chains: one group, private buses, nothing half-built ===")
-- ---------------------------------------------------------------------------
-- Distinct IDs per call, so the group and its stages can be told apart.
---@return cvgl.SuperColliderManager
local function chainPool()
    local p = newPool()
    local seq = 7000
    p.nextID = function() seq = seq + 1; return seq end
    return p
end

local function msgs_of(out, pattern)
    local found = {}
    for _, m in ipairs(out.msgs) do
        if m.addr:match(pattern) then table.insert(found, m) end
    end
    return found
end

local function arg_of(msg, name)
    for i = 5, #msg.args - 1 do
        if msg.args[i] == name then return msg.args[i + 1] end
    end
end

-- Every chain bus is claimed at a width the send map gives, so this section's
-- stand-in defs get one. noiseSynth/sine/saw are sources (no inlet).
sc_lib.set_send_map({
    sends = {},
    out_widths = { noiseSynth = 1, distSaturate = 1, xsynth = 1, a = 1, b = 1, c = 1,
        mono = 1, stereo = 2, sine = 1, saw = 1, sawChord = 1, phraseDriver = 1, phrase = 1,
        curvy = 1, ctldef = 1, mystery = 1 },
    in_widths = { noiseSynth = {}, distSaturate = { 1 }, xsynth = { 1, 1 }, a = { 1 },
        b = { 1 }, c = { 1 }, mono = { 1 }, stereo = { 1 }, sine = {}, saw = {},
        sawChord = {}, phraseDriver = {}, phrase = { 1 }, curvy = {}, ctldef = {},
        mystery = {} },
})

do
sc = chainPool()
local outC = newOut()
local gid, sids = sc_lib.chain(outC, {
    group = "fx",
    stages = {
        { name = "src", def = "noiseSynth", to = "d1" },
        { name = "d1", def = "distSaturate", to = "d2" },
        { name = "d2", def = "distSaturate" },
    },
})

check("chain returns a group id", gid ~= nil, true)
check("...and one node id per stage", sids and #sids, 3)

local gnew = msgs_of(outC, "/g_new$")
check("one /g_new, for the chain's own group", #gnew, 1)
check("...placed where the caller asked", gnew[1].args[3], 1601)   -- \fx
check("...under the group id chain returned", gnew[1].args[1], gid)

local snew = msgs_of(outC, "/s_new$")
check("one /s_new per stage", #snew, 3)
-- addAction 1 (tail) into the chain's group, in list order: stage N runs after
-- stage N-1 and so reads what it just wrote, in the same block.
check("every stage lands in the chain's group", snew[1].args[4], gid)
check("...at the TAIL, so signal order is list order", snew[1].args[3], 1)

-- The wiring itself: writer's out and reader's `in` are the same bus, and
-- consecutive links get different buses.
check("stage 1 writes a link bus", arg_of(snew[1], "out"), 200)
check("...which stage 2 reads", arg_of(snew[2], "in"), 200)
check("stage 2 writes the NEXT bus, not the one it reads",
    arg_of(snew[2], "out"), 201)
check("...which stage 3 reads", arg_of(snew[3], "in"), 201)
check("the source reads nothing", arg_of(snew[1], "in"), nil)
check("the last stage writes no link", arg_of(snew[3], "out"), nil)

-- --- Done actions, by name --------------------------------------------------
-- A bare 14 in a cue is a number nobody can check. The guard matters more than
-- the names: `doneAction = nil` from a typo would drop the argument, the synth
-- would keep its own default of 2, and the chain would simply never end.
check("done.freeGroup is 14", sc_lib.done.freeGroup, 14)
check("done.freeSelf is the SynthDef default", sc_lib.done.freeSelf, 2)
check("done.freeAllInGroup is the one that leaves the group standing",
    sc_lib.done.freeAllInGroup, 13)
check("an unknown done name throws rather than returning nil",
    pcall(function() return sc_lib.done.freeGrp end), false)

-- --- fan-out: one writer, one bus, N readers --------------------------------
-- In.ar does not consume a bus, so a source feeding three effects costs ONE
-- slot. Getting this wrong -- a bus per reader -- would quarter the pool for
-- no reason and would still sound identical, so only a count catches it.
sc = chainPool()
local outF = newOut()
local fanG, fanIds = sc_lib.chain(outF, {
    stages = {
        { name = "src", def = "noiseSynth", to = { "a", "b", "c" } },
        { name = "a", def = "distSaturate" },
        { name = "b", def = "distSaturate" },
        { name = "c", def = "distSaturate" },
    },
})
local fanSnew = msgs_of(outF, "/s_new$")
check("a fan-out spawns every stage", #fanSnew, 4)
check("...and claims ONE bus for the shared source", sc.chain_next, 1)
check("the source writes it", arg_of(fanSnew[1], "out"), 200)
check("...and all three readers read it", arg_of(fanSnew[2], "in") == 200
    and arg_of(fanSnew[3], "in") == 200 and arg_of(fanSnew[4], "in") == 200, true)
check("a reader nobody reads gets no out", arg_of(fanSnew[2], "out"), nil)
check("named stages are addressable in the returned ids",
    fanIds.src, fanIds[1])

-- `stage` and `stage.in` are the same target, so two writers using one each
-- have identical `to` sets: one shared bus, summed.
sc = chainPool()
local outM = newOut()
sc_lib.chain(outM, {
    stages = {
        { def = "noiseSynth", to = "d" },
        { def = "noiseSynth", to = "d.in" },
        { name = "d", def = "distSaturate" },
    },
})
local mixSnew = msgs_of(outM, "/s_new$")
check("`d` and `d.in` are one target: both writers share a bus",
    arg_of(mixSnew[1], "out") ~= nil and arg_of(mixSnew[1], "out") == arg_of(mixSnew[2], "out"), true)
check("...which the reader reads", arg_of(mixSnew[3], "in"), arg_of(mixSnew[1], "out"))
check("...and it is one bus", sc.chain_next, 1)

-- Two writers that BOTH fan out to the same two slots, and nobody else writes
-- them: one shared bus, no copies.
sc = chainPool()
local outO = newOut()
sc_lib.chain(outO, {
    stages = {
        { def = "noiseSynth", to = { "a", "b" } },
        { def = "noiseSynth", to = { "b", "a" } },
        { name = "a", def = "distSaturate" },
        { name = "b", def = "distSaturate" },
    },
})
local oSnew = msgs_of(outO, "/s_new$")
check("two writers with the same {a,b} target set share ONE bus", sc.chain_next, 1)
check("...no copies", #oSnew, 4)
check("...both write it and both slots read it", arg_of(oSnew[1], "out") == 200
    and arg_of(oSnew[2], "out") == 200 and arg_of(oSnew[3], "in") == 200
    and arg_of(oSnew[4], "in") == 200, true)

-- A stage with no `to` writes nothing, and a stage nothing writes reads
-- nothing: there is no implicit "previous stage".
sc = chainPool()
local outR = newOut()
sc_lib.chain(outR, {
    stages = {
        { def = "noiseSynth" },
        { def = "noiseSynth" },
    },
})
local rootSnew = msgs_of(outR, "/s_new$")
check("a source with no `to` sets no out", arg_of(rootSnew[1], "out"), nil)
check("...a following stage does not read it", arg_of(rootSnew[2], "in"), nil)
check("...and nothing writes, so no bus is claimed", sc.chain_next, 0)

-- An empty `to` list (a cue that builds its targets dynamically) is no `to`.
sc = chainPool()
local outE = newOut()
local emptyG = sc_lib.chain(outE, { stages = { { def = "noiseSynth", to = {} } } })
check("an empty `to` list builds", emptyG ~= nil, true)
check("...and sets no out", arg_of(msgs_of(outE, "/s_new$")[1], "out"), nil)
check("...and claims no bus", sc.chain_next, 0)

-- A stage called "wet" is just a name: checked against ~sends names by exact match.
sc = chainPool()
check("a stage named like nothing in ~sends builds", sc_lib.chain(newOut(), {
    stages = { { def = "noiseSynth", to = "wet" }, { name = "wet", def = "distSaturate" } } }) ~= nil, true)

-- `in<k>`: a specific input.
sc = chainPool()
local outI2 = newOut()
sc_lib.chain(outI2, {
    stages = {
        { def = "noiseSynth", to = "x.in2" },
        { name = "x", def = "xsynth" },
    },
})
local i2Snew = msgs_of(outI2, "/s_new$")
check("stage.in2 sets in2", arg_of(i2Snew[2], "in2"), arg_of(i2Snew[1], "out"))
check("...and not `in`", arg_of(i2Snew[2], "in"), nil)

-- Every malformed stage list is refused BEFORE anything is claimed, so a typo
-- costs nothing to recover from.
local refuse_msgs = {}
local real_printc_refuse = printc
printc = function(_, msg) refuse_msgs[#refuse_msgs + 1] = msg end
local function refused(name, stages, pattern)
    refuse_msgs = {}
    sc = chainPool()
    local out = newOut()
    local g = sc_lib.chain(out, { stages = stages })
    check(name, g == nil and #out.msgs == 0 and #sc.released == 0 and sc.chain_next == 0, true)
    if pattern then
        check("...and says why", (refuse_msgs[#refuse_msgs] or ""):find(pattern, 1, true) ~= nil, true)
    end
end
-- A dangling connection is warned about (yellow, once) and dropped; the chain builds.
function dropped(name, stages, pattern)
    refuse_msgs = {}
    local colors = {}
    local prev = printc
    printc = function(c, msg) colors[#colors + 1] = c; refuse_msgs[#refuse_msgs + 1] = msg end
    sc = chainPool()
    local g = sc_lib.chain(newOut(), { stages = stages })
    printc = prev
    check(name, g ~= nil and colors[1] == "yellow", true)
    check("...and says what was dropped", (refuse_msgs[1] or ""):find(pattern, 1, true) ~= nil, true)
end
refused("a writer reaching an EARLIER stage is refused", {
    { name = "b", def = "b" },
    { def = "a", to = "b" },
}, "List order is execution order")
refused("a stage writing itself is refused", {
    { name = "a", def = "a", to = "a" },
}, "List order is execution order")
dropped("an unknown name is dropped, the chain builds", {
    { def = "a", to = "nope" },
    { def = "b" },
}, "'nope'")
refused("two stages with one name are refused", {
    { name = "x", def = "a" },
    { name = "x", def = "b" },
}, "two stages are called 'x'")
refused("a stage name with a dot is refused", {
    { name = "x.y", def = "a" },
}, "without a `.`")
refused("a slot on a name that is not a stage is refused", {
    { def = "a", to = "harm.in2" },
    { bus = "harm", to = "c" },
    { name = "c", def = "c" },
}, "is a bus, not a stage")
refused("a malformed target is refused", {
    { def = "a", to = "b.c.d" },
    { name = "b", def = "b" },
}, "not 'stage' or 'stage.slot'")
refused("in1 is refused (the first input is `in`)", {
    { def = "a", to = "b.in1" },
    { name = "b", def = "b" },
}, "first input is `in`")
refused("a non-string, non-table `to` is refused", {
    { def = "a", to = 5 },
}, "malformed `to`")
refused("a duplicate in one `to` list is refused", {
    { def = "a", to = { "b", "b.in" } },
    { name = "b", def = "b" },
}, "twice")

-- The reader-side keys are refused, each pointing at `to` on the writer.
refused("`inputs` is refused, naming `to`", {
    { name = "a", def = "a" },
    { def = "b", inputs = "a" },
}, "`to = \"<this stage's name>\"`")
refused("`inputs = false` is refused too", {
    { def = "a" },
    { def = "b", inputs = false },
}, "`inputs` = false")
refused("`from` is refused, naming `to`", {
    { name = "a", def = "a" },
    { def = "b", from = "a" },
}, "has `from`")
refused("`map` is refused, naming `to`", {
    { name = "a", def = "a" },
    { def = "b", map = { freq = "a" } },
}, "`to = \"<this stage's name>.<control>\"`")

-- A name that is more than one kind of thing is an error, not a priority.
refused("a stage and a bus sharing a name are refused", {
    { name = "h", def = "a", to = "h" },
    { bus = "h", to = "c" },
    { name = "c", def = "c" },
}, "both a stage and a bus")
refused("two buses with one name are refused", {
    { name = "w", def = "a", to = "h" },
    { bus = "h", to = "c" },
    { bus = "h", to = "c" },
    { name = "c", def = "c" },
}, "two buses are called 'h'")
refused("a bus entry with a def is refused", {
    { bus = "h", def = "a", to = "c" },
}, "both `bus` and `def`")

-- The caller's stage tables are theirs. A cue that reuses one per frame would
-- otherwise carry a stale `in` from the previous chain into the next.
local reused = { name = "r", def = "distSaturate", args = { dur = 0.5 } }
sc = chainPool()
sc_lib.chain(newOut(), { stages = { { def = "noiseSynth", to = "r" }, reused } })
check("chain does not write into the caller's args", reused.args["in"], nil)
local reusedW = { def = "noiseSynth", to = "r2", args = { dur = 0.5 } }
sc = chainPool()
sc_lib.chain(newOut(), { stages = { reusedW, { name = "r2", def = "distSaturate" } } })
check("...nor `out` into a writer's args", reusedW.args["out"], nil)

-- An exhausted pool must cost nothing at all: no group, no stages, and the
-- links already claimed handed back.
sc = chainPool()
sc.chain_channels = 1
local outX = newOut()
local badGid = sc_lib.chain(outX, {
    stages = { { def = "a", to = "b" }, { name = "b", def = "b", to = "c" },
        { name = "c", def = "c" } },
})
check("an exhausted bus pool builds no chain", badGid, nil)
check("...and emits nothing at all", #outX.msgs, 0)
check("...and hands the group id back, with its claimed buses",
    #sc.released, 1)
check("...every claim it made is gone", sc.chain_next == 0 and select(2, sc:chainBusPool()), 0)
check("...and warns, with the width and what the pool has left",
    (refuse_msgs[#refuse_msgs] or ""):find("needs 1 ch for", 1, true) ~= nil
    and (refuse_msgs[#refuse_msgs] or ""):find("0 of 1 free, largest run 0", 1, true) ~= nil, true)
check("...naming the setting to raise",
    (refuse_msgs[#refuse_msgs] or ""):find("numAudioBusChannels", 1, true) ~= nil, true)

-- A stage that cannot spawn takes the whole chain with it: a half-built chain
-- plays unrouted and nothing would ever free its group.
sc = chainPool()
local realPool = sc.poolBufferFor
sc.poolBufferFor = function() return -1, false end
local outY = newOut()
local halfGid = sc_lib.chain(outY, {
    stages = {
        { def = "noiseSynth", to = "dist" },
        { name = "dist", def = "distSaturate",
          args = { val = sc_lib.phrase({ x = { 0, 1 }, y = { 1, 0 } }) } },
    },
})
sc.poolBufferFor = realPool
check("a stage that cannot spawn fails the chain", halfGid, nil)
check("...and the group it already made is freed",
    #msgs_of(outY, "/n_free$"), 1)

-- A one-stage chain is a group with one synth in it and no links at all.
sc = chainPool()
local out1 = newOut()
local soloGid = sc_lib.chain(out1, { stages = { { def = "noiseSynth" } } })
check("a single-stage chain needs no link bus", soloGid ~= nil, true)
check("...and claims none", sc.chain_next, 0)

check("chain refuses an empty stage list",
    sc_lib.chain(newOut(), { stages = {} }), nil)
printc = real_printc_refuse
end

-- ---------------------------------------------------------------------------
print("\n=== chain `to` a control: /n_mapa, and named buses ===")
-- ---------------------------------------------------------------------------

local function index_of(out, msg)
    for idx, m in ipairs(out.msgs) do
        if m == msg then return idx end
    end
end

do
-- Two controls on the same stage, each driven by a different writer.
sc = chainPool()
local outMap = newOut()
local mapG, mapIds = sc_lib.chain(outMap, {
    stages = {
        { name = "drv", def = "phraseDriver", args = { dur = 2 }, to = { "freqP", "ampP" } },
        { name = "freqP", def = "phrase", to = "s.freq" },
        { name = "ampP", def = "phrase", to = "s.amp" },
        { name = "s", def = "sine" },
    },
})
check("a chain with map targets builds", mapG ~= nil, true)

local mapSnew = msgs_of(outMap, "/s_new$")
check("still one /s_new per stage", #mapSnew, 4)
check("the mapped stage gets no `in`", arg_of(mapSnew[4], "in"), nil)

local mapMapa = msgs_of(outMap, "/n_mapa$")
check("one /n_mapa per mapped control", #mapMapa, 2)
check("...naming the mapped stage's node id", mapMapa[1].args[1], mapIds[4])
check("...sorted by control name (amp first)", mapMapa[1].args[2], "amp")
check("...on ampP's bus", mapMapa[1].args[3], arg_of(mapSnew[3], "out"))
check("...and freq", mapMapa[2].args[1] .. "/" .. mapMapa[2].args[2], mapIds[4] .. "/freq")
check("...on freqP's bus", mapMapa[2].args[3], arg_of(mapSnew[2], "out"))
check("both /n_mapa land after stage 4's /s_new",
    index_of(outMap, mapMapa[1]) > index_of(outMap, mapSnew[4])
        and index_of(outMap, mapMapa[2]) > index_of(outMap, mapSnew[4]), true)

-- Two controls on one stage from ONE writer: one bus, two /n_mapa, sorted.
sc = chainPool()
local outTwo = newOut()
sc_lib.chain(outTwo, {
    stages = {
        { def = "phraseDriver", to = { "s.freq", "s.amp" } },
        { name = "s", def = "sine" },
    },
})
local twoMapa = msgs_of(outTwo, "/n_mapa$")
check("one writer onto two controls: two /n_mapa", #twoMapa, 2)
check("...sorted by control name", twoMapa[1].args[2] .. "," .. twoMapa[2].args[2], "amp,freq")
check("...from one bus", twoMapa[1].args[3] == twoMapa[2].args[3] and sc.chain_next == 1, true)

-- A writer read by `in` and mapped shares ONE bus.
sc = chainPool()
local outBoth = newOut()
sc_lib.chain(outBoth, {
    stages = {
        { def = "noiseSynth", to = { "d", "s.freq" } },
        { name = "d", def = "distSaturate" },
        { name = "s", def = "sine" },
    },
})
check("a writer feeding an input and a map claims one bus", sc.chain_next, 1)
local bothSnew = msgs_of(outBoth, "/s_new$")
local bothMapa = msgs_of(outBoth, "/n_mapa$")
check("...shared with the `in` reader", bothMapa[1].args[3], arg_of(bothSnew[2], "in"))

-- Malformed map targets are refused before anything is claimed.
local map_msgs = {}
printc = function(_, msg) map_msgs[#map_msgs + 1] = msg end
local function map_refused(name, stages, pattern)
    map_msgs = {}
    sc = chainPool()
    local out = newOut()
    local g = sc_lib.chain(out, { stages = stages })
    check(name, g == nil and #out.msgs == 0 and sc.chain_next == 0, true)
    check("...and says why", (map_msgs[#map_msgs] or ""):find(pattern, 1, true) ~= nil, true)
end
map_refused("a map target on a stage before the writer is refused", {
    { name = "s", def = "sine" },
    { def = "a", to = "s.freq" },
}, "List order is execution order")
dropped("a map target on an unknown stage is dropped, the chain builds", {
    { def = "a", to = "nope.freq" },
    { name = "s", def = "sine" },
}, "'nope.freq'")
map_refused("a control in both args and a map target is refused", {
    { def = "a", to = "s.freq" },
    { name = "s", def = "sine", args = { freq = 440 } },
}, "also a key in that stage's own args")

printc = real_printc_refuse

-- --- named buses: three writers, two readers --------------------------------
sc = chainPool()
local outB = newOut()
local busG, busIds = sc_lib.chain(outB, {
    stages = {
        { name = "w1", def = "mono", to = "harm" },
        { name = "w2", def = "mono", to = "harm" },
        { name = "w3", def = "mono", to = "harm" },
        { bus = "harm", to = { "x.in2", "y.in2" } },
        { name = "x", def = "xsynth" },
        { name = "y", def = "xsynth" },
    },
})
check("a named bus with three writers and two readers builds", busG ~= nil, true)
local busSnew = msgs_of(outB, "/s_new$")
check("the bus entry is not a node: one /s_new per stage", #busSnew, 5)
check("...and has no id", busIds[4], nil)
check("...but the stage ids are still positions", busIds.x, busIds[5])
check("all three writers write one bus", arg_of(busSnew[1], "out") ~= nil
    and arg_of(busSnew[1], "out") == arg_of(busSnew[2], "out")
    and arg_of(busSnew[2], "out") == arg_of(busSnew[3], "out"), true)
check("...both readers read it as in2", arg_of(busSnew[4], "in2") == arg_of(busSnew[1], "out")
    and arg_of(busSnew[5], "in2") == arg_of(busSnew[1], "out"), true)
check("...and the readers' `in` stays unset", arg_of(busSnew[4], "in"), nil)
check("...one pooled bus", sc.chain_next, 1)

-- The bus entry's position does not matter: first in the list, last in the list.
sc = chainPool()
local outB2 = newOut()
local busG2 = sc_lib.chain(outB2, {
    stages = {
        { bus = "harm", to = "x.in2" },
        { name = "w1", def = "mono", to = "harm" },
        { name = "x", def = "xsynth" },
    },
})
check("a bus entry's position does not affect ordering", busG2 ~= nil, true)

local bus_msgs = {}
printc = function(_, msg) bus_msgs[#bus_msgs + 1] = msg end
local function bus_refused(name, stages, pattern)
    bus_msgs = {}
    sc = chainPool()
    local out = newOut()
    local g = sc_lib.chain(out, { stages = stages })
    check(name, g == nil and #out.msgs == 0 and sc.chain_next == 0 and #sc.released == 0, true)
    check("...and says why", (bus_msgs[#bus_msgs] or ""):find(pattern, 1, true) ~= nil, true)
end
dropped("a bus nobody writes is dropped, the chain builds", {
    { bus = "orphan", to = "x" },
    { name = "x", def = "a" },
}, "written by no stage")
dropped("a bus with no `to` is dropped, the chain builds", {
    { name = "w", def = "a", to = "harm" },
    { bus = "harm" },
}, "has no `to`")
bus_refused("a bus targeting a bus is refused", {
    { name = "w", def = "a", to = "h1" },
    { bus = "h1", to = "h2" },
    { bus = "h2", to = "x" },
    { name = "x", def = "a" },
}, "reaches stage inputs or controls only")
bus_refused("a writer after a reader of its bus is refused", {
    { name = "x", def = "a" },
    { name = "w", def = "a", to = "harm" },
    { bus = "harm", to = "x.in2" },
}, "List order is execution order")
-- An undeclared name ("hamr") lists the stages, buses and ~sends names.
bus_msgs = {}
sc = chainPool()
check("a typo'd bus name is dropped, the rest builds", sc_lib.chain(newOut(), { stages = {
    { name = "w", def = "a", to = "hamr" },
    { bus = "harm", to = "x.in2" },
    { name = "x", def = "a" },
} }) ~= nil, true)
check("...listing the stages", bus_msgs[#bus_msgs]:find("Stages: w, x", 1, true) ~= nil, true)
check("...the buses", bus_msgs[#bus_msgs]:find("Buses ({ bus = }): harm", 1, true) ~= nil, true)
check("...and what ~sends says about the send map", bus_msgs[#bus_msgs]:find("~sends buses:", 1, true) ~= nil, true)

printc = real_printc_refuse
end

-- ---------------------------------------------------------------------------
print("\n=== patch cables: a slot hears the sum of its cables, a copy appears only when needed ===")
-- ---------------------------------------------------------------------------
-- Every stand-in def writes 2 channels (so a copy is linkCopy2 and buses are
-- packed 2 apart); D, T and sine are 1 wide, being mapped onto a control.
local w2 = { "A", "B", "P", "E", "S", "W", "X", "Z" }
local cable_map = { sends = {}, out_widths = { D = 1, T = 1, sine = 1 },
    in_widths = { D = {}, T = { 1 }, sine = {}, X = { 2, 2 } } }
for _, d in ipairs(w2) do
    cable_map.out_widths[d] = 2
    cable_map.in_widths[d] = cable_map.in_widths[d] or { 2 }
end
cable_map.in_widths.S, cable_map.in_widths.W = {}, {}
sc_lib.set_send_map(cable_map)
local function cable_chain(stages)
    sc = chainPool()
    local out = newOut()
    local g, ids = sc_lib.chain(out, { stages = stages })
    local seq, copies = {}, {}
    for i, m in ipairs(msgs_of(out, "/s_new$")) do
        seq[i] = m.args[1]
        if m.args[1]:match("^linkCopy") then copies[#copies + 1] = m end
    end
    return g, out, seq, copies, ids
end
local function snew_n(out, n) return msgs_of(out, "/s_new$")[n] end

do
-- a -> { pan, eq }, b -> pan: pan hears a+b, eq hears only a. ONE copy.
local g, out, seq, copies = cable_chain({
    { name = "a", def = "A", to = { "pan", "eq" } },
    { name = "b", def = "B", to = "pan" },
    { name = "pan", def = "P" },
    { name = "eq", def = "E" },
})
check("a->{pan,eq} + b->pan builds", g ~= nil, true)
check("...needs exactly one copy", #copies, 1)
check("...placed after both writers and immediately before pan",
    table.concat(seq, ","), "A,B,linkCopy2,P,E")
check("...a writes its own bus", arg_of(snew_n(out, 1), "out"), 200)
check("...pan's slot has its own bus", arg_of(snew_n(out, 3), "out"), 202)
check("...b writes straight onto pan's bus", arg_of(snew_n(out, 2), "out"), 202)
check("...the copy adds a's bus onto pan's", arg_of(copies[1], "in") == 200
    and arg_of(copies[1], "out") == 202, true)
check("...pan reads its own bus", arg_of(snew_n(out, 4), "in"), 202)
check("...eq reads a's bus directly (hears only a)", arg_of(snew_n(out, 5), "in"), 200)
check("...two pooled buses", sc.chain_next, 2)

-- plain fan-out: no copies. plain fan-in: no copies.
local _, _, seqF, copF = cable_chain({
    { name = "s", def = "S", to = { "a", "b", "c" } },
    { name = "a", def = "A" }, { name = "b", def = "A" }, { name = "c", def = "A" },
})
check("plain fan-out needs no copy", #copF, 0)
local gI, outI, _, copI = cable_chain({
    { def = "W", to = "x" }, { def = "W", to = "x" }, { name = "x", def = "X" },
})
check("plain fan-in needs no copy", #copI, 0)
check("...the writers share the reader's bus", arg_of(snew_n(outI, 1), "out") == arg_of(snew_n(outI, 3), "in")
    and arg_of(snew_n(outI, 2), "out") == arg_of(snew_n(outI, 3), "in"), true)
check("...one bus", sc.chain_next, 1)

-- a writer with several targets, ONE of them shared with another writer: only
-- that target needs the copy; mixed with a map: a control with two writers.
local _, outM2, seqM, copM = cable_chain({
    { def = "D", to = "s.freq" },
    { def = "D", to = "s.freq" },
    { name = "s", def = "sine" },
})
check("two writers onto one control need no copy", #copM, 0)
local mapaM = msgs_of(outM2, "/n_mapa$")
check("...and one /n_mapa, onto the shared bus", #mapaM == 1 and mapaM[1].args[3] == arg_of(snew_n(outM2, 1), "out"), true)
check("...both writers write it", arg_of(snew_n(outM2, 2), "out"), mapaM[1].args[3])
local _, outM3, _, copM3 = cable_chain({
    { name = "w", def = "D", to = { "s.freq", "t" } },
    { name = "v", def = "D", to = "s.freq" },
    { name = "s", def = "sine" },
    { name = "t", def = "T" },
})
local mapaM3 = msgs_of(outM3, "/n_mapa$")
check("a multi-target writer plus another into a control: one copy", #copM3, 1)
check("...the control maps to the slot's bus (the copy's out)", mapaM3[1].args[3], arg_of(copM3[1], "out"))
check("...t reads w's own bus", arg_of(snew_n(outM3, 5), "in"), arg_of(snew_n(outM3, 1), "out"))
check("...the other writer writes the slot's bus", arg_of(snew_n(outM3, 2), "out"), arg_of(copM3[1], "out"))

-- named bus whose single target has another writer: the bus's writers write the
-- slot's bus directly (no copy).
local _, outN1, _, copN1 = cable_chain({
    { name = "w1", def = "W", to = "harm" },
    { name = "w2", def = "W", to = "x.in2" },
    { bus = "harm", to = "x.in2" },
    { name = "x", def = "X" },
})
check("a named bus whose target has another writer: no copy (single target)", #copN1, 0)
check("...both writers write the slot's bus, x reads it", arg_of(snew_n(outN1, 1), "out") == arg_of(snew_n(outN1, 2), "out")
    and arg_of(snew_n(outN1, 1), "out") == arg_of(snew_n(outN1, 3), "in2"), true)
check("...one bus", sc.chain_next, 1)

-- named bus with two targets, one of which has another writer: one copy.
local _, outN2, seqN2, copN2 = cable_chain({
    { name = "w1", def = "W", to = "harm" },
    { name = "w2", def = "W", to = "x.in2" },
    { bus = "harm", to = { "x.in2", "y.in2" } },
    { name = "x", def = "X" },
    { name = "y", def = "X" },
})
check("a named bus with two targets, one shared with another writer: one copy", #copN2, 1)
check("...ordered before the shared receiver", table.concat(seqN2, ","), "W,W,linkCopy2,X,X")
check("...harm's bus is the copy's source and y reads it directly",
    arg_of(copN2[1], "in") == arg_of(snew_n(outN2, 1), "out")
        and arg_of(snew_n(outN2, 5), "in2") == arg_of(copN2[1], "in"), true)
check("...x reads the summed slot bus", arg_of(snew_n(outN2, 4), "in2"), arg_of(copN2[1], "out"))
check("...w2 writes it directly", arg_of(snew_n(outN2, 2), "out"), arg_of(copN2[1], "out"))

-- a stage into a named bus AND elsewhere: copy into the bus, before its readers.
local _, outN3, seqN3, copN3 = cable_chain({
    { name = "w1", def = "W", to = { "harm", "z" } },
    { name = "w2", def = "W", to = "harm" },
    { bus = "harm", to = "x.in2" },
    { name = "x", def = "X" },
    { name = "z", def = "Z" },
})
check("a stage into a named bus and elsewhere: one copy into the bus", #copN3, 1)
check("...before the bus's reader", table.concat(seqN3, ","), "W,W,linkCopy2,X,Z")
check("...w2 and the copy write the same bus, x reads it", arg_of(snew_n(outN3, 2), "out") == arg_of(copN3[1], "out")
    and arg_of(snew_n(outN3, 4), "in2") == arg_of(copN3[1], "out"), true)
end

-- spawnGroup on its own, since a cue may want a group without a chain.
sc = chainPool()
local outG = newOut()
local plainG = sc_lib.spawnGroup(outG, { group = "decode" })
check("spawnGroup emits /g_new", outG:find("/g_new$") ~= nil, true)
check("...into the named group", outG:find("/g_new$").args[3], 1602)
check("...and returns the id", plainG, outG:find("/g_new$").args[1])

-- ---------------------------------------------------------------------------
-- `to = "<~sends destination>"` on a spawn or a chain stage: sets args.out to
-- the destination's bus after checking the def's `out:` width (map.out_widths)
-- against the destination's. Sends are plain stages (send<W> / sendDup<W>, from
-- synths/send.scd, sendDup.scd); a pan body is a plain stage too.
-- ---------------------------------------------------------------------------
print("")
print("=== `to`: destination resolved on stages and spawns ===")
local send_map_tbl
send_map_tbl = {
    sends = {
        { name = "reverb", bus = 100, chans = 2 },
        { name = "bRev",   bus = 110, chans = 4 },
        { name = "main",   bus = 120, chans = 8 },
        { name = "solo",   bus = 130, chans = 1 },
    },
    out_widths = { mono = 1, stereo = 2, wide = 16, pan8 = 8, xs = 2,
        send2 = 2, send4 = 4, sendDup2 = 2, sendDup4 = 4,
        sine = 1, phraseDriver = 1, phrase = 1, curvy = 1, fx1 = 1 },
    in_widths = { pan8 = { 1 }, send2 = { 2 }, send4 = { 4 }, sendDup2 = { 1 }, sendDup4 = { 1 },
        xs = { 1, 2 }, sine = {}, phraseDriver = {}, phrase = { 1 }, curvy = {}, fx1 = { 1 } },
}
sc_lib.set_send_map(send_map_tbl)

local function send_chain(stages)
    sc = chainPool()
    local out = newOut()
    local g, ids = sc_lib.chain(out, { stages = stages })
    return g, out, ids
end
local function last_snew(out)
    local snew = msgs_of(out, "/s_new$")
    return snew[#snew].args[1], snew[#snew]
end

do
local g1, o1 = send_chain({
    { name = "src", def = "mono", to = "snd" },
    { name = "snd", def = "sendDup2", to = "reverb", args = { amp = 0.25 } },
})
local d1, m1 = last_snew(o1)
check("to: a sendDup2 stage is built", g1 ~= nil and d1, "sendDup2")
check("...out is the destination bus", arg_of(m1, "out"), 100)
check("...amp is the level", arg_of(m1, "amp"), 0.25)
check("...in is the source's link bus", arg_of(m1, "in"), 200)
check("...and the send's writer claimed no bus of its own", sc.chain_next, 1)

local _, o2 = send_chain({ { name = "src", def = "stereo", to = "snd" },
    { name = "snd", def = "send2", to = "reverb", args = { amp = 1 } } })
check("to: send2 reads stereo, out is the bus", arg_of(select(2, last_snew(o2)), "out"), 100)

local _, o3 = send_chain({ { name = "src", def = "wide", to = "snd" },
    { name = "snd", def = "send4", to = "bRev", args = { amp = 1 } } })
check("to: send4 reads the first 4 of a 16ch source", arg_of(select(2, last_snew(o3)), "out"), 110)

local _, o4 = send_chain({ { name = "src", def = "mono", to = "pan" },
    { name = "pan", def = "pan8", to = "main", args = { pos = 0.25 } } })
local _, m4 = last_snew(o4)
check("to: a pan body writes its destination bus", arg_of(m4, "out"), 120)
check("...and keeps its own args", arg_of(m4, "pos"), 0.25)

-- A source writing straight to a send needs no stage in between.
local _, o4b = send_chain({ { def = "stereo", to = "reverb" } })
check("to: a source writes a ~sends bus directly", arg_of(select(2, last_snew(o4b)), "out"), 100)
check("...and claims no chain bus", sc.chain_next, 0)

local keep_stage = { name = "snd", def = "send2", to = "reverb", args = { amp = 0.5 } }
send_chain({ { name = "src", def = "stereo", to = "snd" }, keep_stage })
check("chain does not write `out` into the caller's stage args", keep_stage.args.out, nil)

end

local real_printc_send = printc
local send_warnings = {}
printc = function(_, msg) send_warnings[#send_warnings + 1] = msg end

local function send_refused(name, stages, pattern)
    send_warnings = {}
    local g, o = send_chain(stages)
    check(name, g == nil and #o.msgs == 0 and #sc.released == 0, true)
    check("...and says why", (send_warnings[#send_warnings] or ""):find(pattern, 1, true) ~= nil, true)
end
do
send_warnings = {}
local gnar, onar = send_chain({ { def = "send2", to = "bRev" } })
check("to: a NARROWER writer builds (send2 -> 4ch dest)", gnar ~= nil, true)
check("...writing the destination's bus", arg_of(select(2, last_snew(onar)), "out"), 110)
check("...with a note", (send_warnings[#send_warnings] or ""):find(
    "'send2' writes 2 of 4 channels of 'bRev' (from channel 0)", 1, true) ~= nil, true)
send_warnings = {}
send_chain({ { def = "send2", to = "bRev" } })
check("...said once per (def, destination)", #send_warnings, 0)
check("to: sendDup2 -> 8ch dest builds", (send_chain({ { def = "sendDup2", to = "main" } })) ~= nil, true)
check("to: a non-send def narrower than its dest builds",
    (send_chain({ { def = "stereo", to = "main" } })) ~= nil, true)
send_refused("to: a WIDER writer is refused (wide -> 8ch dest)",
    { { def = "wide", to = "main" } },
    "writes 16 channels but 'main' is 8 wide")
send_refused("to: a def with no `out:` is refused",
    { { def = "mystery", to = "reverb" } },
    "offers no `out:`, so `to` cannot place it")
send_warnings = {}
check("to: an unknown destination is dropped, the chain builds",
    (send_chain({ { def = "sendDup2", to = "nowhere" } })) ~= nil, true)
check("...listing the known names", (send_warnings[#send_warnings] or ""):find(
    "reverb, bRev, main, solo", 1, true) ~= nil, true)
send_refused("to together with args.out is refused",
    { { def = "sendDup2", to = "reverb", args = { out = 5 } } },
    "both to = 'reverb' and args.out")
send_refused("to together with args.out is refused for a stage target too",
    { { def = "mono", to = "x", args = { out = 5 } }, { name = "x", def = "send2" } },
    "both to = 'x' and args.out")
send_refused("a list of two ~sends buses is refused",
    { { def = "stereo", to = { "reverb", "reverb" } } },
    "twice")
send_refused("a mixed ~sends list still checks width per target (a wider copy into a send)",
    { { def = "wide", to = { "solo", "main" } } },
    "writes 16 channels but '")
check("writers of different widths into one ~sends bus build (each checked on its own)",
    (send_chain({ { def = "mono", to = "main" }, { def = "stereo", to = "main" } })) ~= nil, true)
send_refused("...but a wider one among them is still refused",
    { { def = "mono", to = "main" }, { def = "wide", to = "main" } },
    "writes 16 channels but 'main' is 8 wide")
check("a mixed ~sends list with a narrower copy builds",
    (send_chain({ { def = "mono", to = { "solo", "reverb" } } })) ~= nil, true)
send_refused("a stage and a ~sends bus sharing a name are refused",
    { { name = "reverb", def = "mono" } },
    "both a ~sends bus and a stage")
send_refused("a ~sends target on a { bus = } entry is refused",
    { { name = "w", def = "mono", to = "h" },
      { bus = "h", to = "reverb" } },
    "reaches stage inputs or controls only")
send_refused("a bad `to` in a LATER stage still builds nothing (no group, no claims)",
    { { name = "src", def = "mono", to = { "a", "b" } },
      { name = "a", def = "sendDup2", to = "reverb" },
      { name = "b", def = "wide", to = "main" } },
    "stage 3")

-- --- patch cables onto a ~sends bus ------------------------------------------
-- A multi-target writer reaching a ~sends bus always goes through a copy (the
-- send's bus is fixed, not pooled), placed right after the writer.
do
sc = chainPool()
local outS = newOut()
local gS = sc_lib.chain(outS, { stages = {
    { name = "src", def = "stereo", to = { "snd", "reverb" } },
    { name = "snd", def = "send2", to = "reverb" },
} })
check("a mixed { stage, ~sends } list builds", gS ~= nil, true)
local snS = msgs_of(outS, "/s_new$")
local seqS = {}
for i, m in ipairs(snS) do seqS[i] = m.args[1] end
check("...one copy, right after the writer", table.concat(seqS, ","), "stereo,linkCopy2,send2")
check("...src writes its own pooled bus", arg_of(snS[1], "out"), 200)
check("...the copy adds it onto the send's fixed bus", arg_of(snS[2], "in") == 200
    and arg_of(snS[2], "out") == 100, true)
check("...the stage target reads the pooled bus directly", arg_of(snS[3], "in"), 200)
check("...one pooled bus", sc.chain_next, 1)

-- Two writers into one ~sends bus: both write it directly, no copy.
sc = chainPool()
local outS2 = newOut()
sc_lib.chain(outS2, { stages = {
    { def = "stereo", to = "reverb" }, { def = "stereo", to = "reverb" } } })
check("two writers into one ~sends bus: no copy, both write it",
    #msgs_of(outS2, "/s_new$") == 2 and arg_of(msgs_of(outS2, "/s_new$")[1], "out") == 100
        and arg_of(msgs_of(outS2, "/s_new$")[2], "out") == 100, true)

-- link_copy_widths, when the send map lists it, bounds the copy widths.
local mapNow = require("lib.sc.sends").load_send_map()
if mapNow then
    mapNow.link_copy_widths = { 1, 4 }
    sc = chainPool()
    local outW = newOut()
    local seen = {}
    local pc = printc
    printc = function(_, msg) seen[#seen + 1] = msg end
    local gW = sc_lib.chain(outW, { stages = {
        { def = "stereo", to = { "x", "reverb" } }, { name = "x", def = "send2" } } })
    printc = pc
    check("a copy width not in link_copy_widths is refused", gW == nil and #outW.msgs == 0, true)
    check("...naming the def", (seen[#seen] or ""):find("linkCopy2", 1, true) ~= nil, true)
    mapNow.link_copy_widths = { 2 }
    sc = chainPool()
    check("...and a listed width builds", sc_lib.chain(newOut(), { stages = {
        { def = "stereo", to = { "x", "reverb" } }, { name = "x", def = "send2" } } }) ~= nil, true)
    mapNow.link_copy_widths = nil
else
    print("(skipped link_copy_widths: no sc_lib.load_send_map)")
end
end

-- Input width: a reader wider than its writer (map.in_widths vs out_widths).
-- Allowed unless it is a cable: the bus is sized to the reader and the channels
-- nobody writes read as silence.
local function claimed_widths()
    local w = {}
    for _, c in pairs(sc.chain_slots) do w[#w + 1] = c.width end
    table.sort(w)
    return table.concat(w, ",")
end
send_warnings = {}
check("in: send2 reading a mono source builds (its bus is 2 wide)",
    (send_chain({ { name = "src", def = "mono", to = "snd" },
        { name = "snd", def = "send2", to = "reverb" } })) ~= nil, true)
check("...with a note", (send_warnings[#send_warnings] or ""):find(
    "'mono' writes 1 of 2 channels", 1, true) ~= nil, true)
check("...the bus is sized to the reader", claimed_widths(), "2")
send_warnings = {}
check("in: send4 reading a mono source builds too (its bus is 4 wide)",
    (send_chain({ { name = "src", def = "mono", to = "snd" },
        { name = "snd", def = "send4", to = "bRev" } })) ~= nil, true)
check("...the bus is sized to the reader", claimed_widths(), "4")
check("in: a reader of a named bus wider than its writer sizes the bus to the reader",
    (send_chain({ { name = "w", def = "mono", to = "h" }, { bus = "h", to = "snd" },
        { name = "snd", def = "send4", to = "bRev" } })) ~= nil
    and claimed_widths() == "4", true)
-- Every bus is claimed at the MAX over its uses.
do
    local stages13 = { { name = "s0", def = "mono", to = "s1" } }
    for i = 1, 11 do
        stages13[#stages13 + 1] = { name = "s" .. i, def = "fx1", to = "s" .. (i + 1) }
    end
    stages13[#stages13 + 1] = { name = "s12", def = "fx1" }
    check("12 one-wide links build", (send_chain(stages13)) ~= nil, true)
    local channels, in_use = sc:chainBusPool()
    check("...and claim 12 channels in total", in_use, 12)

    -- A cable read in place at +k: the writer's key reaches channel k.
    local g, o = send_chain({ { name = "w", def = "stereo", to = "1->snd" },
        { name = "snd", def = "sendDup2", to = "reverb" } })
    check("a cable read in place at +1 builds", g ~= nil, true)
    check("...its key is at least k+1 wide", claimed_widths(), "2")
    local sn = msgs_of(o, "/s_new$")
    check("...and the reader's `in` is the writer's bus + 1", arg_of(sn[2], "in"), arg_of(sn[1], "out") + 1)

    -- A named bus: the max of its writers and its readers.
    check("a named bus read wider than its writers is sized to the reader",
        send_chain({ { name = "a", def = "mono", to = "h" }, { name = "b", def = "mono", to = "h" },
            { bus = "h", to = "x.in2" }, { name = "x", def = "xs" } }) ~= nil
        and claimed_widths(), "2")
    check("a named bus written wider than its readers is sized to the writers",
        send_chain({ { name = "a", def = "stereo", to = "h" }, { bus = "h", to = "snd" },
            { name = "snd", def = "sendDup2", to = "reverb" } }) ~= nil
        and claimed_widths(), "2")
end
send_refused("in: a channel cable into a wider reader is refused (read in place)",
    { { name = "w", def = "stereo", to = "1->snd" },
      { name = "snd", def = "send2", to = "reverb" } },
    "channel-selected cable, which is 1 wide")
send_refused("in: writing a def the send map does not know is refused as not built",
    { { name = "src", def = "mono", to = "m" }, { name = "m", def = "mystery" } },
    "stage 2 ('mystery') is not a built def")
send_refused("in: writing .in on a source is refused",
    { { name = "src", def = "mono", to = "x.in" }, { name = "x", def = "mono" } },
    "does not exist")
send_refused("in: a slot past the receiver's input count is refused",
    { { name = "src", def = "mono", to = "x.in3" }, { name = "x", def = "xs" } },
    "has 2 input(s), so 'x.in3' does not exist")
send_refused("in: a writer missing from out_widths is refused (no fallback width)",
    { { name = "src", def = "unlisted", to = "snd" }, { name = "snd", def = "send2", to = "reverb" } },
    "stage 1 ('unlisted') has no width in the send map")
check("...and no claims are left", sc.chain_next, 0)

do
    sc_lib.set_send_map(nil)
    send_warnings = {}
    sc = chainPool()
    local o = newOut()
    local g = sc_lib.chain(o, { stages = { { name = "src", def = "mono", to = "snd" },
        { name = "snd", def = "sendDup2" } } })
    check("a chain with no send map is refused, with no claims and nothing emitted",
        g == nil and #o.msgs == 0 and #sc.released == 0 and sc.chain_next == 0, true)
    check("...saying to boot the SC server",
        (send_warnings[#send_warnings] or ""):find("Boot the SC server", 1, true) ~= nil, true)
    sc_lib.set_send_map(send_map_tbl)
end

do
    check("chans_of: a destination's width", sc_lib.chans_of("bRev"), 4)
    check("chans_of: a mono destination", sc_lib.chans_of("solo"), 1)
    send_warnings = {}
    check("chans_of: an unknown name is nil", sc_lib.chans_of("nope"), nil)
    check("...naming the known destinations",
        (send_warnings[#send_warnings] or ""):find("Known: reverb, bRev, main, solo", 1, true) ~= nil, true)
    sc_lib.set_send_map(nil)
    send_warnings = {}
    check("chans_of: no send map is nil", sc_lib.chans_of("main"), nil)
    check("...saying to boot the SC server",
        (send_warnings[#send_warnings] or ""):find("boot the SC server", 1, true) ~= nil, true)
    sc_lib.set_send_map(send_map_tbl)
end

-- Multi-input: a -> x.in, b -> x.in2 (xs has in_widths { 1, 2 }).
local gm, om = send_chain({
    { name = "a", def = "mono", to = "x" },
    { name = "b", def = "stereo", to = "x.in2" },
    { name = "x", def = "xs" },
})
local snew_m = msgs_of(om, "/s_new$")
local bus_a, bus_b = arg_of(snew_m[1], "out"), arg_of(snew_m[2], "out")
check("multi: writers into in and in2 build", gm ~= nil, true)
check("...in is the first writer's bus", arg_of(snew_m[3], "in"), bus_a)
check("...in2 is the second writer's bus", arg_of(snew_m[3], "in2"), bus_b)
check("...and the two buses differ", bus_a ~= nil and bus_a ~= bus_b, true)

-- The named-bus form of the same: a voice into `in`, a shared mix into `in2`.
local gnb, onb = send_chain({
    { name = "v", def = "mono", to = "x" },
    { name = "s1", def = "stereo", to = "harm" },
    { name = "s2", def = "stereo", to = "harm" },
    { bus = "harm", to = "x.in2" },
    { name = "x", def = "xs" },
})
local snb = msgs_of(onb, "/s_new$")
check("multi: a named bus feeds in2", gnb ~= nil and arg_of(snb[4], "in2") == arg_of(snb[2], "out")
    and arg_of(snb[4], "in") == arg_of(snb[1], "out"), true)

send_refused("multi: an unequal-width pair of writers onto one bus is refused",
    { { name = "a", def = "mono", to = "h" }, { name = "b", def = "stereo", to = "h" },
      { bus = "h", to = "x.in2" }, { name = "x", def = "xs" } },
    "different widths")
check("multi: a narrower writer on the second input builds (inside the slot)",
    (send_chain({ { name = "a", def = "mono", to = "x" }, { name = "b", def = "mono", to = "x.in2" },
      { name = "x", def = "xs" } })) ~= nil, true)
send_refused("multi: a reader before its writer is refused",
    { { name = "x", def = "xs" }, { name = "a", def = "mono", to = "x" } },
    "List order is execution order")
local gf = send_chain({ { def = "xs" } })
check("multi: a stage nothing writes is not checked", gf ~= nil, true)
local gf2 = send_chain({ { name = "a", def = "stereo", to = "x.in2" },
    { name = "x", def = "xs" } })
check("...nor is an unfed `in`", gf2 ~= nil, true)

-- Map targets: from a 1-wide writer only.
local gmap, omap = send_chain({ { name = "a", def = "mono", to = "x.freq" },
    { name = "x", def = "mystery" } })
check("map: a 1-wide writer onto a control builds", gmap ~= nil, true)
check("...as one /n_mapa", #msgs_of(omap, "/n_mapa$"), 1)
send_refused("map: a 2-wide writer onto a control is refused",
    { { name = "a", def = "stereo", to = "x.freq" }, { name = "x", def = "mystery" } },
    "writes 2 channels, but 'x.freq' is a control map, which takes one")
send_refused("map: a named bus of 2-wide writers onto a control is refused",
    { { name = "a", def = "stereo", to = "h" }, { bus = "h", to = "x.freq" },
      { name = "x", def = "mystery" } },
    "control map")

-- A map onto a control the def lacks is dropped (warned) when the send map lists the def's
-- controls (def_controls); a def it does not list is not checked.
do
    local sm = send_map_tbl
    sm.out_widths.ctldef = 1
    sm.def_controls = { ctldef = { "freq", "amp" } }
    send_warnings = {}
    check("map: a control the def lacks is dropped, the chain builds, listing the def's controls",
        (send_chain({ { name = "a", def = "mono", to = "x.frq" }, { name = "x", def = "ctldef" } })) ~= nil
        and (send_warnings[#send_warnings] or ""):find("'ctldef' has no control 'frq'. It has: freq, amp", 1, true) ~= nil,
        true)
    local gk = send_chain({ { name = "a", def = "mono", to = "x.freq" },
        { name = "x", def = "ctldef" } })
    check("map: a control the def has builds", gk ~= nil, true)
    check("map: a def missing from def_controls is not checked", gmap ~= nil, true)
    local gk2 = send_chain({ { name = "a", def = "mono", to = "x.whatever" },
        { name = "x", def = "mystery" } })
    check("...(an unlisted def, any control)", gk2 ~= nil, true)
    sm.def_controls = nil
end

-- Channel select: "<k>->target" sends channel k (0-based) down one cable as a
-- 1-wide signal, at (writer bus + k).
local gch, och = send_chain({ { name = "a", def = "stereo", to = "1->x.freq" },
    { name = "x", def = "mystery" } })
local snch = msgs_of(och, "/s_new$")
check("k->: a 2-wide writer onto a control builds", gch ~= nil, true)
check("...mapped from the writer's bus + 1", msgs_of(och, "/n_mapa$")[1].args[3],
    arg_of(snch[1], "out") + 1)
local gch0, och0 = send_chain({ { name = "a", def = "stereo", to = "0->x.freq" },
    { name = "x", def = "mystery" } })
check("...and channel 0 is the bus itself", msgs_of(och0, "/n_mapa$")[1].args[3],
    arg_of(msgs_of(och0, "/s_new$")[1], "out"))
send_refused("k->: an unprefixed map from a 2-wide writer suggests it",
    { { name = "a", def = "stereo", to = "x.freq" }, { name = "x", def = "mystery" } },
    "\"0->x.freq\"")
send_refused("k->: a channel past the writer's width is refused",
    { { name = "a", def = "stereo", to = "2->x.freq" }, { name = "x", def = "mystery" } },
    "numbered 0 to 1")
send_refused("k->: a malformed prefix is refused (letter)",
    { { name = "a", def = "stereo", to = "a->x.freq" }, { name = "x", def = "mystery" } },
    "malformed channel select")
send_refused("k->: a malformed prefix is refused (negative)",
    { { name = "a", def = "stereo", to = "-1->x.freq" }, { name = "x", def = "mystery" } },
    "malformed channel select")
send_refused("k->: a prefix with no target is refused",
    { { name = "a", def = "stereo", to = "1->" }, { name = "x", def = "mystery" } },
    "malformed channel select")
send_refused("k->: the same cable twice is refused",
    { { name = "a", def = "stereo", to = { "0->x.freq", "0->x.freq" } },
      { name = "x", def = "mystery" } },
    "twice")
send_refused("k->: a cable into a reader wider than 1 is refused",
    { { name = "a", def = "stereo", to = "0->snd" }, { name = "snd", def = "send2", to = "reverb" } },
    "channel-selected cable, which is 1 wide")

-- Into a 1-wide `in`: read in place at bus + 1, no copy stage.
local gci, oci = send_chain({ { name = "a", def = "stereo", to = "1->snd" },
    { name = "snd", def = "sendDup2", to = "reverb" } })
local snci = msgs_of(oci, "/s_new$")
check("k->: into a 1-wide in builds, with no copy", gci ~= nil and #snci, 2)
check("...in is writer bus + 1", arg_of(snci[2], "in"), arg_of(snci[1], "out") + 1)

-- Into a named bus another writer feeds: linkCopy1, its `in` at bus + 1.
local gcb, ocb = send_chain({
    { name = "a", def = "mono", to = "h" },
    { name = "b", def = "stereo", to = "1->h" },
    { bus = "h", to = "snd" },
    { name = "snd", def = "sendDup2", to = "reverb" },
})
local sncb = msgs_of(ocb, "/s_new$")
local seqcb = {}
for i, m in ipairs(sncb) do seqcb[i] = m.args[1] end
check("k->: into a shared named bus builds a linkCopy1",
    gcb ~= nil and table.concat(seqcb, ","), "mono,stereo,linkCopy1,sendDup2")
check("...copy reads the writer's bus + 1", arg_of(sncb[3], "in"), arg_of(sncb[2], "out") + 1)
check("...and adds onto the bus the other writer writes", arg_of(sncb[3], "out"), arg_of(sncb[1], "out"))
check("...which the reader reads", arg_of(sncb[4], "in"), arg_of(sncb[1], "out"))

-- Unprefixed and prefixed cables from one writer coexist: the writer's own
-- bus is untouched for the plain one.
local gco, oco = send_chain({
    { name = "src", def = "stereo", to = { "snd", "1->x.freq" } },
    { name = "snd", def = "sendDup2", to = "reverb" },
    { name = "x", def = "mystery" },
})
local snco = msgs_of(oco, "/s_new$")
check("k->: plain and prefixed cables from one writer build", gco ~= nil, true)
check("...the plain one reads the whole bus", arg_of(snco[2], "in"), arg_of(snco[1], "out"))
check("...the prefixed one maps bus + 1", msgs_of(oco, "/n_mapa$")[1].args[3],
    arg_of(snco[1], "out") + 1)

-- A writer with only a cable still gets its own bus; into a 1-wide ~sends bus.
local gcs, ocs = send_chain({ { name = "a", def = "stereo", to = "1->solo" } })
local sncs = msgs_of(ocs, "/s_new$")
check("k->: onto a 1-wide ~sends bus via linkCopy1", gcs ~= nil and sncs[2].args[1], "linkCopy1")
check("...in is writer bus + 1, out the send's bus", arg_of(sncs[2], "in") == arg_of(sncs[1], "out") + 1
    and arg_of(sncs[2], "out") == 130, true)
send_warnings = {}
check("k->: onto a wider ~sends bus builds (first channel)",
    (send_chain({ { name = "a", def = "stereo", to = "1->reverb" } })) ~= nil, true)
check("...with a note", (send_warnings[#send_warnings] or ""):find(
    "writes 1 of 2 channels of 'reverb'", 1, true) ~= nil, true)
end

-- spawn
sc = chainPool()
local so = newOut()
local sid = sc_lib.spawn(so, { def = "mono", to = "solo", args = { freq = 440 } })
local _, sm = last_snew(so)
check("spawn: `to` sets out to the destination bus", sid ~= nil and arg_of(sm, "out"), 130)
check("...and keeps its args", arg_of(sm, "freq"), 440)
local spawn_args = { freq = 440 }
sc_lib.spawn(newOut(), { def = "mono", to = "solo", args = spawn_args })
check("spawn does not write `out` into the caller's args", spawn_args.out, nil)

send_warnings = {}
local so2 = newOut()
check("spawn: a wider writer is refused", sc_lib.spawn(so2, { def = "wide", to = "main" }), nil)
check("...and emits nothing", #so2.msgs, 0)
check("...saying so", (send_warnings[1] or ""):find("'main' is 8 wide", 1, true) ~= nil, true)
check("spawn: a narrower writer spawns", sc_lib.spawn(newOut(), { def = "stereo", to = "main" }) ~= nil, true)
check("spawn: unknown destination is refused",
    sc_lib.spawn(newOut(), { def = "mono", to = "nowhere" }), nil)

printc = real_printc_send

-- ---------------------------------------------------------------------------
print("\n=== array controls: /n_setn, not a pooled buffer ===")
-- ---------------------------------------------------------------------------

;(function()
local arr_warnings = {}
local real_printc_arr = printc
printc = function(_, msg) arr_warnings[#arr_warnings + 1] = msg end

sc_lib.set_synth_controls({
    sawChord = {
        intervals = { rate = "control", default = { 0, 4, 7, 12 }, channels = 4 },
        amp = { rate = "control", default = 0.1, channels = 1 },
        wave = { rate = "control", default = 0, channels = 1 },
    },
})

local function setn_of(out) return out:find("/n_setn$") end
local function has_arg(m, name)
    for _, a in ipairs(m.args) do if a == name then return true end end
    return false
end

sc = newPool()
arr_warnings = {}
local outA4 = newOut()
local a4 = sc_lib.spawn(outA4, { def = "sawChord", args = { amp = 0.2, intervals = { 0, 3, 7, 10 } } })
check("array: spawn succeeds", a4 ~= nil, true)
check("array: /s_new lacks the array arg", has_arg(outA4:find("/s_new$"), "intervals"), false)
check("array: no buffer pooled", sc.claims, 0)
local n4 = setn_of(outA4)
check("array: /n_setn emitted", n4 ~= nil, true)
check("array: /n_setn args", n4 and arr({ n4.args[1], n4.args[3], n4.args[4], n4.args[5], n4.args[6], n4.args[7] }), "4001,4,0,3,7,10")
check("array: /n_setn name", n4 and n4.args[2], "intervals")
check("array: sent after /s_new", outA4.msgs[#outA4.msgs].addr:match("/n_setn$") ~= nil, true)
check("array: no unknown-arg warning", #arr_warnings, 0)

sc = newPool()
local outA2 = newOut()
sc_lib.spawn(outA2, { def = "sawChord", args = { intervals = { 5, 9 } } })
local n2 = setn_of(outA2)
check("array: shorter table sets count 2", n2 and n2.args[3], 2)
check("array: shorter table values", n2 and n2.args[4] .. "," .. n2.args[5], "5,9")

sc = newPool()
arr_warnings = {}
local outA5 = newOut()
sc_lib.spawn(outA5, { def = "sawChord", args = { amp = 0.2, intervals = { 1, 2, 3, 4, 5 } } })
check("array: too-long table sends no /n_setn", setn_of(outA5), nil)
check("array: too-long table is not pooled", sc.claims, 0)
check("array: too-long table is reported", (arr_warnings[1] or ""):find("sawChord.intervals", 1, true) ~= nil
    and arr_warnings[1]:find("4", 1, true) ~= nil and arr_warnings[1]:find("5", 1, true) ~= nil, true)

sc = newPool()
local outW = newOut()
sc_lib.spawn(outW, { def = "sawChord", args = { wave = { 0, 1, 0 } } })
check("array: table on a channels-1 control still pools", sc.claims, 1)
check("array: ...and sends no /n_setn", setn_of(outW), nil)

sc_lib.set_synth_controls(nil)
sc = newPool()
local outNM = newOut()
sc_lib.spawn(outNM, { def = "sawChord", args = { intervals = { 0, 3, 7, 10 } } })
check("array: no manifest still pools", sc.claims, 1)
check("array: no manifest sends no /n_setn", setn_of(outNM), nil)

sc_lib.set_synth_controls({
    sawChord = { intervals = { rate = "control", default = { 0, 4, 7, 12 }, channels = 4 } },
})
require("lib.sc.args").node_defs[5001] = "sawChord"
sc = newPool()
local outSP = newOut()
sc_lib.set(outSP, "chord", { intervals = { 0, 5, 7, 11 } })
local sp = setn_of(outSP)
check("array: set emits /n_setn", sp ~= nil, true)
check("array: set emits no /n_set for it", outSP:find("/n_set$"), nil)
check("array: set count", sp and sp.args[3], 4)
require("lib.sc.args").node_defs[5001] = nil

printc = real_printc_arr
sc_lib.set_synth_controls(nil)
end)()

-- ---------------------------------------------------------------------------
print("\n=== a pooled table sets the def's count ===")
sc_lib.set_synth_controls({
    randomIndex = { weightsBuf = { rate = "control", default = 0 },
                    count = { rate = "control", default = 0 } },
    twoTables   = { aBuf = { rate = "control", default = 0 }, bBuf = { rate = "control", default = 0 },
                    count = { rate = "control", default = 0 } },
})
sc = newPool()
local cnt1 = sc_lib.resolve_args(newOut(), 4101, { weightsBuf = { 1, 1, 8 } }, nil, "randomIndex")
check("count: set from #table on spawn", cnt1.count, 3)
local cnt2, cnt2_has = sc_lib.resolve_args(newOut(), 4101, { weightsBuf = { 1, 1, 8, 2, 2 } }, nil, "randomIndex")
check("count: resent on an in-place rewrite", cnt2.count, 5)
check("count: in-place rewrite still has args", cnt2_has, true)
check("count: in-place rewrite sends no bufnum", cnt2.weightsBuf, nil)
local cnt3 = sc_lib.resolve_args(newOut(), 4102, { weightsBuf = { 1, 1, 8 }, count = 2 }, nil, "randomIndex")
check("count: explicit count wins", cnt3.count, 2)
local cnt4 = sc_lib.resolve_args(newOut(), 4103, { aBuf = { 1, 2 }, bBuf = { 1, 2, 3 } }, nil, "twoTables")
check("count: two tables leave count alone", cnt4.count, nil)
local cnt5 = sc_lib.resolve_args(newOut(), 4104, { outAmpBuf = { 1, 0 } }, nil, "nothingKnown")
check("count: def without a count control", cnt5.count, nil)
sc_lib.set_synth_controls(nil)

-- ---------------------------------------------------------------------------
print("\n=== chain leak warning ===")
-- ---------------------------------------------------------------------------
local leak_msgs = {}
local real_printc_leak = printc
printc = function(_, msg) leak_msgs[#leak_msgs + 1] = msg end
sc_lib.set_synth_controls({
    sine = { freq = { default = 440 } },
    sendDup2 = { amp = { default = 1 } },
    phraseDriver = { loop = { default = 0 }, doneAction = { default = 14 } },
})
local function leak_count(cfg)
    leak_msgs = {}
    sc = chainPool()
    sc_lib.chain(newOut(), cfg)
    local n = 0
    for _, m in ipairs(leak_msgs) do if m:find("no stage can free") then n = n + 1 end end
    return n
end
check("leak: unkeyed sine -> sendDup2 warns", leak_count({ stages = {
    { name = "a", def = "sine", to = "b" }, { name = "b", def = "sendDup2" } } }), 1)
check("leak: ...with a phraseDriver (loop 0) it does not", leak_count({ stages = {
    { def = "phraseDriver" }, { name = "a", def = "sine", to = "b" }, { name = "b", def = "sendDup2" } } }), 0)
check("leak: phraseDriver loop = 1 warns", leak_count({ stages = {
    { def = "phraseDriver", args = { loop = 1 } }, { name = "a", def = "sine", to = "b" }, { name = "b", def = "sendDup2" } } }), 1)
check("leak: a keyed chain does not", leak_count({ key = "leakKeyed", stages = {
    { name = "a", def = "sine", to = "b" }, { name = "b", def = "sendDup2" } } }), 0)
check("leak: the same signature again does not warn twice", leak_count({ stages = {
    { name = "a", def = "sine", to = "b" }, { name = "b", def = "sendDup2" } } }), 0)
sc_lib.set_synth_controls(nil)
printc = real_printc_leak

print("=== chains: a key already running hands back the running chain ===")
do
sc = chainPool()
local again_msgs = {}
printc = function(_, msg) again_msgs[#again_msgs + 1] = msg end
local keys = {}
sc.persistentID = function(_, key, create)
    if keys[key] then return keys[key], false end
    if not create then return nil, false end
    keys[key] = sc.nextID()
    return keys[key], true
end
local cfgK = { key = "again", fade = false, stages = {
    { name = "src", def = "sine", to = "d1" },
    { name = "d1", def = "sendDup2" },
} }
local g1, s1 = sc_lib.chain(newOut(), cfgK)
local out2 = newOut()
local g2, s2 = sc_lib.chain(out2, cfgK)
check("second call returns the running group", g2, g1)
check("...and the same stage ids", s2 == s1 and s2 ~= nil, true)
check("...by name too", s2 and s2.d1, s1 and s1[2])
check("...and spawns nothing", #out2.msgs, 0)
check("...and says so", again_msgs[#again_msgs] and again_msgs[#again_msgs]:find("already running", 1, true) ~= nil, true)
printc = real_printc_leak
end


-- ---------------------------------------------------------------------------
print("\n=== sc_lib.phrase: pass-through extras ===")
-- ---------------------------------------------------------------------------

check("is_phrase recognises a phrase", sc_lib.is_phrase(sc_lib.phrase{ x = { 0, 1 }, y = { 0, 1 } }), true)
check("is_phrase rejects a plain table", sc_lib.is_phrase({ x = { 0, 1 } }), false)
check("sc_lib.param is gone", sc_lib.param, nil)
check("legacy phrase(cfg) is gone: a cfg table is just a spec with no curve",
    sc_lib.phrase{ dur = 1 }.env, nil)

local pe = sc_lib.phrase{ x = { 0, 1 }, y = { 0, 1 }, modDepth = 0.2, loop = 1 }
check("extras: stored on the object", pe.extra.modDepth == 0.2 and pe.extra.loop == 1, true)
check("extras: curve keys are not extras", pe.extra.x == nil and pe.extra.y == nil, true)
check("extras: absent when none given", sc_lib.phrase{ x = { 0, 1 }, y = { 0, 1 } }.extra, nil)
local pex = pe:expand("val")
check("extras: expand does not emit them", pex.modDepth == nil and pex.loop == nil, true)
check("extras: expand still emits the curve", pex.xBuf ~= nil and pex.scale == 1, true)
check("extras: passthrough of an existing object keeps them", sc_lib.phrase(pe).extra.modDepth, 0.2)
check("extras: resample preserves them", pe:resample(8).extra.modDepth, 0.2)
check("extras: reverse preserves them", pe:reverse().extra.loop, 1)
check("extras: resample copies, not shares", pe:resample(8).extra ~= pe.extra, true)

-- d.phrase: short form, lifting, validation
local d = require("lib.sc.defs")
local real_printc_d = printc
local dwarn = {}
printc = function(_, msg) dwarn[#dwarn + 1] = msg end

local pshort = sc_lib.phrase{ x = { 0, 1 }, y = { 0, 1 } }
local st = d.phrase("env", pshort, { to = "pick" })
check("d.phrase short form wraps to { val = ... }", st.args.val == pshort, true)
check("d.phrase short form keeps def/name/to", st.def == "phrase" and st.name == "env" and st.to == "pick", true)
check("d.phrase table form is unchanged", d.phrase("env", { val = pshort, loop = 1 }).args.loop, 1)
check("d.other is not special-cased", d.sine("s", pshort).args == pshort, true)

sc_lib.set_synth_controls(nil)  -- manifest unavailable: extras pass through unchecked
local pnil = sc_lib.phrase{ x = { 0, 1 }, y = { 0, 1 }, modDepth = 0.2, bogus = 3 }
local stn = d.phrase("env", pnil)
check("d.phrase nil manifest: extras pass through unvalidated",
    stn.args.modDepth == 0.2 and stn.args.bogus == 3, true)

sc_lib.set_synth_controls({ phrase = {
    mod = {}, modDepth = {}, loop = {}, t_reload = {}, offsetLag = {}, scaleLag = {},
    stepQueue = {}, offset = {}, scale = {}, xBuf = {}, yBuf = {},
    cBuf = {}, bezierBuf = {}, interp = {}, ["in"] = {}, out = {},
} })
dwarn = {}
local pm = sc_lib.phrase{ x = { 0, 1 }, y = { 0, 1 }, modDepth = 0.2, loop = 1,
    bogus = 1, xBuf = 5, out = 3 }
local stm = d.phrase("env", pm, { to = "pick" })
check("d.phrase lifts allowed extras into args", stm.args.modDepth == 0.2 and stm.args.loop == 1, true)
check("d.phrase keeps the val", stm.args.val, pm)
check("d.phrase drops an unknown key", stm.args.bogus, nil)
check("d.phrase drops a curve-owned key", stm.args.xBuf, nil)
check("d.phrase drops out", stm.args.out, nil)
check("d.phrase warns once per dropped key", #dwarn, 3)
local allwarn = table.concat(dwarn, "\n")
check("d.phrase warning names the key", allwarn:find("'bogus'") ~= nil, true)
check("d.phrase warning lists the allowed keys", allwarn:find("modDepth") ~= nil, true)
check("the spec itself is not mutated", pm.extra.modDepth == 0.2 and pm.extra.bogus == 1, true)

-- explicit args win over extras; the caller's table is not mutated
dwarn = {}
local callerArgs = { val = sc_lib.phrase{ x = { 0, 1 }, y = { 0, 1 }, modDepth = 0.2, loop = 1 }, modDepth = 0.9 }
local stc = d.phrase("env", callerArgs)
check("d.phrase: an explicit arg wins over an extra", stc.args.modDepth, 0.9)
check("d.phrase: the other extra is still lifted", stc.args.loop, 1)
check("d.phrase: the conflict warns", #dwarn, 1)
check("d.phrase: the caller's args table is not mutated",
    callerArgs.loop == nil and callerArgs.modDepth == 0.9, true)
check("d.phrase: the stage args are a new table", stc.args ~= callerArgs, true)
sc_lib.set_synth_controls(nil)
printc = real_printc_d

-- ---------------------------------------------------------------------------
-- y-only / bare list (generated x) and norm
-- ---------------------------------------------------------------------------
do
    local real_pc = printc
    local w = {}
    printc = function(_, msg) w[#w + 1] = msg end

    check("y-only: x is steps 0..n-1", arr(sc_lib.phrase{ y = { 1, 2, 3, 4, 5 } }.env.x), "0,1,2,3,4")
    check("y-only: stepped x is also 0..n-1", arr(sc_lib.phrase{ y = { 1, 2, 3, 4 }, interp = 0 }.env.x), "0,1,2,3")
    check("y-only norm: interpolated spans 0..1", arr(sc_lib.phrase{ y = { 1, 2, 3, 4, 5 }, norm = true }.env.x), "0,0.25,0.5,0.75,1")
    check("y-only norm: interp=0 gives n equal steps", arr(sc_lib.phrase{ y = { 1, 2, 3, 4 }, interp = 0, norm = true }.env.x), "0,0.25,0.5,0.75")
    check("y-only norm: interp=false is stepped", arr(sc_lib.phrase{ y = { 1, 2 }, interp = false, norm = true }.env.x), "0,0.5")
    check("y-only norm: opts.interp=0 is stepped", arr(sc_lib.phrase({ y = { 1, 2 }, norm = true }, { interp = 0 }).env.x), "0,0.5")
    check("y-only: val alias", arr(sc_lib.phrase{ val = { 1, 2, 3 } }.env.x), "0,1,2")
    check("y-only: y is kept", arr(sc_lib.phrase{ val = { 1, 2, 3 } }.env.y), "1,2,3")
    local bl = sc_lib.phrase{ 5, 0.5, 4 }
    check("bare list: x generated", arr(bl.env.x), "0,1,2")
    check("bare list: y from the array", arr(bl.env.y), "5,0.5,4")
    check("y-only n==1: x = {0}", arr(sc_lib.phrase{ y = { 7 } }.env.x), "0")
    check("y-only n==1 stepped: x = {0}", arr(sc_lib.phrase{ y = { 7 }, interp = 0 }.env.x), "0")
    check("y-only n==1: no warning", #w, 0)

    check("norm: explicit x divided by last", arr(sc_lib.phrase{ x = { 0, 2, 3, 8 }, y = { 1, 2, 3, 4 }, norm = true }.env.x), "0,0.25,0.375,1")
    check("no norm: x untouched", arr(sc_lib.phrase{ x = { 0, 2, 3, 8 }, y = { 1, 2, 3, 4 } }.env.x), "0,2,3,8")
    local np = sc_lib.phrase{ { 0, 1 }, { 2, 5 }, { 4, 3 }, norm = true }
    check("norm: pair list x", arr(np.env.x), "0,0.5,1")
    check("norm: pair list y", arr(np.env.y), "1,5,3")
    check("y-only norm n==1: x = {0}", arr(sc_lib.phrase{ y = { 7 }, norm = true }.env.x), "0")
    check("norm: no warning so far", #w, 0)
    local nz = sc_lib.phrase{ x = { 0, 0 }, y = { 1, 2 }, norm = true }
    check("norm last x 0: x unchanged", arr(nz.env.x), "0,0")
    check("norm last x 0: warns", #w, 1)
    check("norm does not leak into extra", sc_lib.phrase{ x = { 0, 1 }, y = { 1, 2 }, norm = true }.extra, nil)
    check("phrase(3) is still constant", sc_lib.phrase(3).scale == 0 and sc_lib.phrase(3).offset == 3 and sc_lib.phrase(3).env == nil, true)

    printc = real_pc
end

-- ---------------------------------------------------------------------------
-- A curve by name: sc_lib.phrase{ bezier = <name> } reads a Bezier buffer the
-- boot script loaded and shared via /sampleMap (docs/score-curve-buffers-plan.md
-- piece 5). The name resolves at spawn through sc:getSampleBufferIdByName,
-- which answers 0 -- the null buffer -- for a name it does not know.
do
    local curve_warn = {}
    local pc = printc
    printc = function(_, msg) curve_warn[#curve_warn + 1] = msg end

    ---@return cvgl.SuperColliderManager

    local function curvePool(names)
        local p = newPool()
        function p:getSampleBufferIdByName(name) return names[name] or 0 end
        return p
    end
    sc = curvePool({ ["page~stave~env"] = 310 })

    local c = sc_lib.phrase{ bezier = "page~stave~env" }
    check("a curve phrase is a phrase", sc_lib.is_phrase(c), true)
    check("a curve defaults offset 0, scale 1", c.offset .. "/" .. c.scale, "0/1")
    check("a curve carries no env", c.env == nil, true)
    local e = c:expand("ampEnv")
    check("a curve expands to its bufnum", e.bezierBuf, 310)
    check("a curve sends no x/y buffers", e.xBuf == nil and e.yBuf == nil, true)
    check("a curve sends offset/scale", e.offset .. "/" .. e.scale, "0/1")

    local c2 = sc_lib.phrase{ bezier = "page~stave~env", offset = 200, scale = 4000,
        interp = 1, modDepth = 0.1 }
    local e2 = c2:expand("val")
    check("a curve's offset/scale/interp", e2.offset .. "/" .. e2.scale .. "/"
        .. e2.interp, "200/4000/1")
    check("a phrase control rides on a curve as extra", c2.extra and c2.extra.modDepth, 0.1)

    -- Resolved at spawn, not at construction: a curve built before its buffer
    -- arrived works once it has.
    local late = sc_lib.phrase{ bezier = "late" }
    local ok, msg = pcall(late.expand, late, "val")
    check("an unknown curve errors in expand", ok, false)
    check("and the error names the curve", tostring(msg):find("'late'") ~= nil, true)
    sc = curvePool({ late = 311 })
    check("the same phrase resolves once the buffer exists", late:expand("val").bezierBuf, 311)

    -- Constructor refusals.
    check("curve plus x/y is refused",
        pcall(sc_lib.phrase, { bezier = "a", x = { 0, 1 }, y = { 0, 1 } }), false)
    check("curve plus a pair list is refused",
        pcall(sc_lib.phrase, { { 0, 0 }, { 1, 1 }, bezier = "a" }), false)
    check("a non-string curve is refused", pcall(sc_lib.phrase, { bezier = 3 }), false)
    check("an empty curve name is refused", pcall(sc_lib.phrase, { bezier = "" }), false)
    local rok, rmsg = pcall(c.resample, c, 8)
    check("resample on a curve errors", rok, false)
    check("and says it is a curve", tostring(rmsg):find("bezier 'page~stave~env'") ~= nil, true)

    -- Window: the span of the curve read over 0..1, sent as offset + scale.
    sc = curvePool({ ["page~stave~env"] = 310, a = 312 })
    local cw = sc_lib.phrase{ bezier = "page~stave~env", window = { 0.25, 0.75 } }
    local ew = cw:expand("val")
    check("a window sends winOffset = p0", ew.winOffset, 0.25)
    check("a window sends winScale = p1 - p0", ew.winScale, 0.5)
    check("no window sends neither", e2.winOffset == nil and e2.winScale == nil, true)
    check("a window is not an extra", cw.extra == nil, true)
    check("a window past 0..1 is passed as is",
        sc_lib.phrase{ bezier = "page~stave~env", window = { -0.5, 1.5 } }:expand("v").winScale, 2)
    check("a window on an x/y phrase is refused",
        pcall(sc_lib.phrase, { x = { 0, 1 }, y = { 0, 1 }, window = { 0, 0.5 } }), false)
    check("a window with no shape is refused", pcall(sc_lib.phrase, { window = { 0, 1 } }), false)
    check("a one-number window is refused",
        pcall(sc_lib.phrase, { bezier = "a", window = { 0.5 } }), false)
    check("a three-number window is refused",
        pcall(sc_lib.phrase, { bezier = "a", window = { 0, 0.5, 1 } }), false)
    check("a non-table window is refused", pcall(sc_lib.phrase, { bezier = "a", window = 0.5 }), false)
    local wsrc = { 0.1, 0.2 }
    local cw2 = sc_lib.phrase{ bezier = "a", window = wsrc }
    wsrc[1] = 0.9
    check("the window is copied, not shared", cw2.window[1], 0.1)

    -- Reverse on a curve flips its window; the buffer is untouched.
    local rc = c:reverse()
    local er = rc:expand("val")
    check("reverse with no window reads 1 -> 0", er.winOffset .. "/" .. er.winScale, "1/-1")
    check("reverse keeps the curve", er.bezierBuf, 310)
    local rw = cw:reverse():expand("val")
    check("reverse swaps the window's ends", rw.winOffset .. "/" .. rw.winScale, "0.75/-0.5")
    check("reverse twice is the original window",
        cw:reverse():reverse():expand("val").winOffset, 0.25)
    check("reverse leaves the original alone", cw.window[1] .. "/" .. cw.window[2], "0.25/0.75")
    local rx = c2:reverse()
    check("reverse keeps offset/scale/interp/extras on a curve",
        rx.offset .. "/" .. rx.scale .. "/" .. rx.interp .. "/" .. rx.extra.modDepth, "200/4000/1/0.1")
    check("withoutBezier drops the window too",
        cw:withoutBezier():expand("val").winOffset == nil, true)
    check("reverse with no shape still errors",
        pcall(function() return sc_lib.phrase{ offset = 1 }:reverse() end), false)

    -- Spawn: the bufnum rides on /s_new, nothing is pooled, nothing warns.
    sc_lib.set_synth_controls({
        curvy = {
            dur = { default = 1 }, loop = { default = 0 },
            offset = { default = 0 }, scale = { default = 1 },
            xBuf = { default = 0 }, yBuf = { default = 0 },
            bezierBuf = { default = 0 },
        },
    })
    sc = curvePool({ ["page~stave~env"] = 310 })
    curve_warn = {}
    local out = newOut()
    local id = sc_lib.spawn(out, { def = "curvy", args = { val = c } })
    local snew = out:find("/s_new$")
    local sent_buf
    for i, a in ipairs(snew and snew.args or {}) do
        if a == "bezierBuf" then sent_buf = snew.args[i + 1] end
    end
    check("a curve spawns", id ~= nil, true)
    check("/s_new carries bezierBuf", sent_buf, 310)
    check("a curve writes no buffer", out:setn_count(), 0)
    check("a curve claims no pool slot", sc.claims, 0)
    check("a sent curve does not warn as unset", #curve_warn, 0)

    -- An unloaded curve refuses the spawn and hands its node ID back.
    sc = curvePool({})
    curve_warn = {}
    out = newOut()
    local refused = sc_lib.spawn(out, { def = "curvy", args = { val = c } })
    check("an unloaded curve refuses the spawn", refused == nil, true)
    check("and sends nothing", #out.msgs, 0)
    check("and releases the node ID", sc.released[1], 4001)
    check("and says why, naming the curve",
        table.concat(curve_warn, "\n"):find("no bezier buffer named 'page~stave~env'") ~= nil, true)

    -- describe reports a curve, loaded or not, and counts an unloaded one.
    sc = curvePool({ ["page~stave~env"] = 310 })
    curve_warn = {}
    check("describe: a loaded curve is no problem",
        sc_lib.describe("curvy", { val = c }), 0)
    check("describe names the curve and its bufnum", table.concat(curve_warn, "\n")
        :find("val%s+bezier 'page~stave~env' %(buf 310%)") ~= nil, true)
    sc = curvePool({})
    curve_warn = {}
    check("describe: an unloaded curve is a problem",
        sc_lib.describe("curvy", { val = c }), 1)
    check("describe says it is not loaded", table.concat(curve_warn, "\n")
        :find("val%s+bezier 'page~stave~env' NOT LOADED") ~= nil, true)
    curve_warn = {}
    sc_lib.describe("curvy", { val = sc_lib.phrase{ bezier = "page~stave~env", scale = 0 } })
    check("describe: a curve under scale 0 is ignored", table.concat(curve_warn, "\n")
        :find("bezier sent but IGNORED") ~= nil, true)

    sc_lib.set_synth_controls(nil)

    -- In a chain an unloaded curve is a dangling connection, like a `to` that
    -- points at nothing: warned yellow once, that curve dropped (the stage holds
    -- at its offset), the rest of the chain built. Plain spawn still refuses.
    local colors = {}
    printc = function(col, msg) colors[#colors + 1] = col; curve_warn[#curve_warn + 1] = msg end
    local function curve_chain(names, stage_args)
        sc = curvePool(names)
        local p = chainPool()
        sc.nextID = p.nextID
        curve_warn, colors = {}, {}
        local o = newOut()
        local g = sc_lib.chain(o, { stages = {
            { def = "phrase", args = stage_args, to = "src.freq" },
            { name = "src", def = "saw" },
        } })
        return g, msgs_of(o, "/s_new$"), o
    end

    local held = sc_lib.phrase{ bezier = "page~stave~env", offset = 220 }
    local g, snews = curve_chain({}, { val = held })
    check("chain: an unloaded curve still builds the chain", g ~= nil, true)
    check("...warning yellow first", colors[1], "yellow")
    check("...saying the bezier is dropped", (curve_warn[1] or ""):find(
        "no bezier buffer named 'page~stave~env'.*That bezier is dropped") ~= nil, true)
    check("...both stages spawn", #snews, 2)
    check("...the phrase stage sends no bezierBuf", arg_of(snews[1], "bezierBuf"), nil)
    check("...and holds at its offset", arg_of(snews[1], "offset"), 220)
    check("...the caller's phrase keeps its bezier", held.bezier, "page~stave~env")

    local sub = { val = held }
    g, snews = curve_chain({}, { sub })
    check("chain: a curve in a spliced sub-table is dropped too",
        g ~= nil and arg_of(snews[1], "bezierBuf") == nil, true)
    check("...without editing the caller's sub-table", sub.val, held)

    curve_chain({}, { val = held })
    check("chain: the dropped-curve warning prints once", #curve_warn, 0)

    g, snews = curve_chain({ ["page~stave~env"] = 310 }, { val = held })
    check("chain: a loaded curve reaches its stage", arg_of(snews[1], "bezierBuf"), 310)
    check("...with no warning", #colors, 0)

    printc = pc
end

-- ---------------------------------------------------------------------------
print("\n=== one curve family: two Phrase values in one args table collide ===")
-- ---------------------------------------------------------------------------
do
    sc = newPool()
    local okc, errc = pcall(sc_lib.resolve_args, newOut(), 4001, {
        a = sc_lib.phrase({ x = { 0, 1 }, y = { 0, 1 } }),
        b = sc_lib.phrase(5),
    })
    check("two Phrase values in one args table throw", okc, false)
    check("...naming both keys", tostring(errc):find("'a' and 'b'") ~= nil, true)
end

-- ---------------------------------------------------------------------------
print("\n=== a full node-ID pool (-1) refuses without emitting ===")
-- ---------------------------------------------------------------------------
do
    local pc = printc
    local said = {}
    printc = function(_, msg) said[#said + 1] = tostring(msg) end
    local function full()
        local p = chainPool()
        p.nextID = function() return -1 end
        p.persistentID = function() return -1, false end
        return p
    end
    local function quiet() return #said == 0 end

    sc = full()
    local out = newOut()
    check("spawn: nextID -1 returns nil", sc_lib.spawn(out, { def = "sineSlider", args = { dur = 0.1 } }), nil)
    check("...and emits nothing", #out.msgs, 0)

    out = newOut()
    check("spawnGroup: nextID -1 returns nil", sc_lib.spawnGroup(out, {}), nil)
    check("...with no /g_new", #out.msgs, 0)

    out = newOut()
    local id, is_new = sc_lib.spawn_persistent(out, { key = "k", def = "sineSlider", args = { dur = 0.1 } })
    check("spawn_persistent: refused returns nil, false", id == nil and is_new == false, true)
    check("...and emits nothing", #out.msgs, 0)

    out = newOut()
    local stages = { { def = "sineSlider", args = { dur = 0.1 } } }
    check("unkeyed chain: nextID -1 returns nil", sc_lib.chain(out, { stages = stages }), nil)
    check("...and emits nothing", #out.msgs, 0)

    out = newOut()
    check("keyed chain: persistentID -1 returns nil",
        sc_lib.chain(out, { key = "ck", stages = stages }), nil)
    check("...and emits nothing", #out.msgs, 0)
    check("none of these print 'already running'", quiet(), true)

    printc = pc
end

-- ---------------------------------------------------------------------------
print("")
if fails > 0 then
    print(string.format("FAILED: %d assertion(s)", fails))
    os.exit(1)
end
print("all lib.sc tests passed")
