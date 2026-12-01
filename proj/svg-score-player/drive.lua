-- File: proj/svg-score-player/drive.lua
--
-- Runs score.lua headless: no engine, no OSC, no SuperCollider. The engine
-- globals the cue's spawns need (`sc`, `printc`) and the MapOSC bundle are
-- stubbed below, so every /s_new the library would send is printed instead
-- and nothing depends on a server.
--
--   luajit proj/svg-score-player/drive.lua               # 45s at 60fps
--   luajit proj/svg-score-player/drive.lua 60            # 60 seconds
--   luajit proj/svg-score-player/drive.lua 45 0.5        # a 0.5fps tick
--   luajit proj/svg-score-player/drive.lua other 45 60   # another cue file
--
-- The cue name is an optional leading argument: a numeric arg[1] is the stop
-- time as before. A coarse frame rate is the useful case -- it is how a frame
-- hitch looks, and what the player's `catchUp` knob decides.

local here = debug.getinfo(1, "S").source:sub(2):match("(.*/)") or "./"
package.path = here .. "../../lua-lib/?.lua;" .. here .. "../../lua-lib/lib/?.lua;"
            .. here .. "?.lua;" .. package.path

local a1, a2, a3 = arg and arg[1], arg and arg[2], arg and arg[3]
local cueName, stopArg, fpsArg = "score", a1, a2
if a1 ~= nil and tonumber(a1) == nil then
    cueName, stopArg, fpsArg = a1, a2, a3
end

-- ---------------------------------------------------------------------------
-- Engine stubs. Same shape as servers/tests/lua/test_sc_lib.lua's.
-- ---------------------------------------------------------------------------

function printc(_, msg) print("      " .. msg) end

local Pool = {}
Pool.__index = Pool
local function newPool()
    return setmetatable({ slots = {}, next_id = 100, node = 2000, keys = {} }, Pool)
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
    return self.keys[key], true
end
function Pool:clearPersistentID(key) self.keys[key] = nil end
-- Chain-bus pool: each key gets exactly `width` channels, packed upward from
-- chainBase. Nothing here frees a bus (that is /n_end's job on the real server),
-- so the pool is just large enough never to run out.
Pool.chainBase, Pool.chainChannels = 200, 1000000
function Pool:poolChainBusFor(node_id, arg_name, width)
    self.chainSlots = self.chainSlots or {}
    self.chainUsed = self.chainUsed or 0
    local key = tostring(node_id) .. "/" .. arg_name
    local c = self.chainSlots[key]
    if c then return (c.width == width) and c.bus or -1, false end
    if not width or width < 1 or self.chainUsed + width > self.chainChannels then return -1, false end
    c = { bus = self.chainBase + self.chainUsed, width = width }
    self.chainUsed = self.chainUsed + width
    self.chainSlots[key] = c
    return c.bus, true
end
function Pool:chainBusPool()
    local used = self.chainUsed or 0
    return self.chainChannels, used, self.chainChannels - used
end
-- Sample map (the boot script's curves SampleManager): every name resolves, to a
-- stable fake buffer id, so bezier phrases spawn and print.
function Pool:getSampleBufferIdByName(name)
    self.samples = self.samples or { n = 0 }
    if not self.samples[name] then
        self.samples.n = self.samples.n + 1
        self.samples[name] = 500 + self.samples.n
    end
    return self.samples[name]
end
function Pool:getSampleBufferCount() return self.samples and self.samples.n or 0 end
function Pool:getSampleBufferIdByIndex() return 0 end
sc = newPool()

local function fmt(v)
    if type(v) == "number" then return string.format("%.4g", v) end
    if type(v) == "table" then
        if #v <= 6 then
            local parts = {}
            for i, x in ipairs(v) do parts[i] = fmt(x) end
            return "{" .. table.concat(parts, ",") .. "}"
        end
        return string.format("{%s,%s,...(%d)...,%s}", fmt(v[1]), fmt(v[2]), #v, fmt(v[#v]))
    end
    return tostring(v)
end

-- Fake MapOSC bundle: prints every message as it would be sent.
local Out = {}
Out.__index = Out
function Out:add(addr, ...)
    local args = { ... }
    local parts = {}
    for i, a in ipairs(args) do parts[i] = fmt(a) end
    print(string.format("        %s %s", addr:gsub("^/sc/%d+", ""), table.concat(parts, " ")))
end
local output = setmetatable({}, Out)

-- ---------------------------------------------------------------------------

local cue = dofile(here .. cueName .. ".lua")
local stop = tonumber(stopArg) or 45
local fps  = tonumber(fpsArg) or 60

cue.init(output, nil, 0)
for i = 0, math.floor(stop * fps) do
    cue.update(nil, nil, output, nil, i / fps, i / fps, "timer")
end
cue.close(output)
