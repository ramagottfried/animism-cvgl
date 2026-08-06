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
check("expands to <name>TimeBuf", ex.freqTimeBuf ~= nil, true)
check("expands to <name>ValBuf", ex.freqValBuf ~= nil, true)
check("x gains a terminator past max phase", arr(ex.freqTimeBuf), "0,0.5,1.001")
check("y holds its last value at the terminator", arr(ex.freqValBuf), "12500,100,100")
check("x and y stay the same length", #ex.freqTimeBuf == #ex.freqValBuf, true)

local reaching = sc_lib.env({ x = { 0.0, 0.5, 1.0 }, y = { 0.7, 0.5, 0.0 } })
local ex2 = reaching:expand("ampEnv")
check("x already at 1.0 still gets the margin", arr(ex2.freqTimeBuf or ex2.ampTimeBuf),
    "0,0.5,1,1.001")

local over = sc_lib.env({ x = { 0.0, 1.001 }, y = { 1, 0 } })
check("x already past the terminator is left alone",
    arr(over:expand("ampEnv").ampTimeBuf), "0,1.001")

check("key without the Env suffix works too",
    short:expand("freq").freqTimeBuf ~= nil, true)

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
    arr(manip:expand("aEnv").aTimeBuf), "0,0.5,1.001")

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
    (args1.ampTimeBuf ~= nil and args1.ampValBuf ~= nil), true)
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
local args3 = sc_lib.resolve_args(out3, 4001, { auxAmpBuf = { 1, 0, 0.5, 0, 0 } })
check("plain table arg still pools", args3.auxAmpBuf ~= nil, true)
check("plain table arg writes one buffer", out3:setn_count(), 1)
sc_lib.resolve_args(newOut(), 4001, { auxAmpBuf = { 0, 1, 0, 0, 0 } })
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
    if a == "freqTimeBuf" then found_time = true end
    if a == "freqValBuf" then found_val = true end
end
check("s_new points at both buffers", found_time and found_val, true)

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
sc_lib.set_persistent(outC, { node_id = 5001, args = { ampOffset = 0.5 } })
check("scalar-only update still emits /n_set", outC:find("/n_set$") ~= nil, true)

-- ---------------------------------------------------------------------------
print("\n=== a synth is not spawned without its buffers ===")
-- ---------------------------------------------------------------------------

-- A pool that refuses everything, as when the server is not up yet.
local DeadPool = {}
DeadPool.__index = DeadPool
local function deadPool()
    return setmetatable({ claims = 0, cleared = {} }, DeadPool)
end
function DeadPool:poolBufferFor() return -1, false end
function DeadPool:configurePool() end
function DeadPool:nextID() return 4001 end
function DeadPool:persistentID() return 5002, true end
function DeadPool:clearPersistentID(k) table.insert(self.cleared, k) end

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

-- ---------------------------------------------------------------------------
print("")
if fails > 0 then
    print(string.format("FAILED: %d assertion(s)", fails))
    os.exit(1)
end
print("all sc env/pool tests passed")
