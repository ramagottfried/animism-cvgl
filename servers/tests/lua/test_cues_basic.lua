-- File: servers/tests/lua/test_cues_basic.lua
--
-- Drives the proj/basic-test cues against a stubbed engine, so cue logic can be
-- checked without the app, a camera, or a running SuperCollider server. Stubs
-- the globals cues touch (`sc` FFI manager, `printc`) and a MapOSC-shaped output
-- bundle that records messages instead of sending them.
--
-- This catches sequencing regressions (wrong trigger counts, drift, metadata
-- leaking into OSC addresses) but NOT audio behaviour -- the SynthDefs still
-- have to be right, and that needs a real sclang.
--
-- Run from the repo root:
--   luajit servers/tests/lua/test_cues_basic.lua
--
-- Exits non-zero if any assertion fails.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-52s %s  got=%s want=%s", name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end

-- --- engine stubs ---------------------------------------------------------

local warnings = {}
printc = function(colour, msg) warnings[#warnings + 1] = msg end

local next_node, ring = 1000, {}
local next_buf, pool = 200, {}
---@type cvgl.SuperColliderManager
sc = {
    timestamp   = function(self, latency) return 0 end,
    nextID      = function(self, tag, durMs) next_node = next_node + 1; return next_node end,
    allocBuffer = function(self, node_id) return 100 + (node_id % 50) end,
    nextRingID  = function(self, key, lo, hi)
        ring[key] = ((ring[key] or lo) + 1) % hi
        return ring[key]
    end,
    getEnvBufId = function(self, slot) return 500 + slot end,
    voiceGroup  = function(self) return 1500 end,
    poolBufferFor = function(self, node_id, arg_name)
        local key = tostring(node_id) .. "/" .. arg_name
        if pool[key] then return pool[key], false end
        next_buf = next_buf + 1; pool[key] = next_buf
        return next_buf, true
    end,
}

--- A MapOSC-shaped bundle that records rather than sends.
local function newBundle()
    local b = { msgs = {} }
    function b:set(t) end
    function b:add(addr, ...) self.msgs[#self.msgs + 1] = { addr, ... } end
    function b:clear() self.msgs = {} end
    return b
end

--- Groups recorded messages by address, collapsing lib.sc's ordered
--- "/sc/00042/b_setn" prefixes down to "/sc/<n>/b_setn".
local function addressCounts(bundle)
    local counts = {}
    for _, m in ipairs(bundle.msgs) do
        local a = tostring(m[1]):gsub("^/sc/%d+", "/sc/<n>")
        counts[a] = (counts[a] or 0) + 1
    end
    return counts
end

-- --- cue_3: looped step pattern driving SuperCollider ---------------------

print("=== cue_3 ===")
local cue3 = dofile("proj/basic-test/cue_3.lua")
local out3 = newBundle()
cue3.init(out3, nil, 0)

-- The pattern is 8 steps of 0.1 with one dotted (0.15), so a cycle is 0.85s.
local triggers = 0
for tick = 0, 254 do                      -- 2.55s at 100Hz = exactly 3 cycles
    local before = #out3.msgs
    cue3.update(nil, nil, out3, nil, tick * 0.01, tick * 0.01, "timer")
    if #out3.msgs > before then triggers = triggers + 1 end
end

local c3 = addressCounts(out3)
check("fires once per step, 3 cycles",        triggers, 24)
check("one synth spawned per step",           c3["/sc/<n>/s_new"], 24)
check("three pooled buffers per step",        c3["/sc/<n>/b_setn"], 72)
check("visual feedback per step",             c3["/gl/layer/1/color"], 24)
-- lib.sc owns the ordered "/sc/<counter>/" prefixes; the cue must not type them.
local cue3_src = io.open("proj/basic-test/cue_3.lua")
local cue3_text = cue3_src:read("*a")
cue3_src:close()
check("no hardcoded /sc/NN in cue source",    cue3_text:match('"/sc/%d') == nil, true)

local before_nontimer = #out3.msgs
cue3.update(nil, nil, out3, nil, 5.0, 5.0, "frame")
check("ignores non-timer sources",            #out3.msgs, before_nontimer)

-- basic-test has no generated synth_controls.lua, so lib.sc's "argument names are
-- NOT being checked" notice is expected here; any other warning is a failure.
local unexpected = {}
for _, w in ipairs(warnings) do
    if not tostring(w):find("no synth_controls.lua", 1, true) then
        unexpected[#unexpected + 1] = w
        print("  WARN: " .. tostring(w))
    end
end
check("spawned via wrapper, no warnings",     #unexpected, 0)

-- --- cue_seq_test: state sequence over frame ticks ------------------------

print("\n=== cue_seq_test ===")
local cueS = dofile("proj/basic-test/cue_seq_test.lua")
local outS = newBundle()
cueS.init(outS, nil, 0)

for tick = 0, 500 do                       -- 5s of frame ticks
    cueS.update(nil, nil, outS, nil, tick * 0.01, tick * 0.01, "frame")
end

local leaked = {}
for _, m in ipairs(outS.msgs) do
    local a = m[1]
    if type(a) ~= "string" or a:sub(1, 1) ~= "/" then leaked[#leaked + 1] = tostring(a) end
end
local cS = addressCounts(outS)
check("no metadata leaked as OSC addresses",  #leaked, 0)
check("hull colour held across its segments", cS["/gl/hull/color"] > 0, true)
check("contour enabled in the last segment",  cS["/gl/contour/color"] > 0, true)
check("emits state every frame tick",         #outS.msgs > 500, true)

print(fails == 0 and "\nALL PASS" or ("\n" .. fails .. " FAILURE(S)"))
os.exit(fails == 0 and 0 or 1)
