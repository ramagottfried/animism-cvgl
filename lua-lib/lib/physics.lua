-- File: lua-lib/lib/physics.lua
--
-- Virtual masses on springs to moving targets (stage 1 of docs/physics-plan.md).
-- The module is the core only: it never reads `analysis`. A cue decides which
-- contours (or MIDI notes, or the mouse) become masses and drives them with
-- follow/untie; every motion happens in world:tick, from the timer.
--
-- Units: the module is unit-agnostic. The cue convention is frame widths on
-- both axes, y up (x 0-1, y = height fraction / aspect), so speed is frame
-- widths per second and energy is mass * (frame widths/s)^2 * 0.5.
--
--   local physics = require("lib.physics")
--
--   world = physics.World:new{
--       tie    = { freq = 2, damp = 0.5 },  -- Hz, damping ratio (1 = critical, < 1 overshoots)
--       anchor = "lerp",                    -- "hold" | "lerp" | "extrapolate"
--       coast  = 0.5,                       -- s, velocity time constant of an untied mass
--       rest   = { speed = 0.01, time = 0.25 }, -- frame widths/s, s: that slow that long = at rest
--       maxDt  = 0.005,                     -- s, longest integration step; longer ticks substep
--       maxGap = 0.1,                       -- s, a longer gap between ticks counts as this long
--       onEvent = function(m, kind, ctx) end, -- kind: "add" | "untie" | "rest" | "remove"
--   }
--   local m = world:add({ x = 0.5, y = 0.5, vx = 0, vy = 0, mass = 1 }, output) -- "add"
--   world:follow(m, x, y, t, vx, vy)   -- tie m to a target stamped t, or move its target
--   world:untie(m, output)             -- "untie": stops following, coasts to rest
--   if source == "timer" then world:tick(cueTime, output) end
--   world:clear(output)                -- in close: "remove" for every mass
--   world.masses                       -- live masses, array in add order
--
-- Config lives on the world as plain fields and is read on every tick, so
-- `world.tie.freq = 3` or `world.anchor = "hold"` apply at once. A mass's own
-- `m.tie` ({ freq, damp }, either key) and `m.coast`, when the cue sets them,
-- win over the world's, key by key.
--
-- Events (onEvent(m, kind, ctx), ctx = the output bundle of the call that fired it):
--   "add"    the mass exists (speed, energy, stretch already set)
--   "untie"  it stopped following (tied false, stretch 0, velocity unchanged)
--   "rest"   untied and below rest.speed for rest.time; "remove" follows at once
--   "remove" the mass leaves world.masses right after the callback, whatever the cause
-- A handler may call add/follow/untie; tick and clear from a handler error. A
-- handler that errors does not break the world: the call finishes its own work,
-- then raises the first handler error.
--
-- Mass fields the module owns (public): id, x, y, vx, vy, mass, speed, energy,
-- stretch, tied, ax, ay (anchor, nil unless tied). A cue may add its own fields,
-- and set mass, tie, coast.
--
-- Private state, the module's own (a cue never names a leading `_`):
--   mass:  _world (nil once removed), _tx _ty (target), _tvx _tvy (its velocity),
--          _prevT (stamp of the latest follow), _gap (that stamp minus the one
--          before, 0 if <= 0), _sx _sy (glide start), _st (glide start time; nil
--          = begins at the first tick), _timer (s below rest.speed),
--          _fc _frun (tick counter at the last follow, follows since a tick)
--   world: _nextId, _last (clock of the latest tick, nil before the first),
--          _ticks (tick calls), _depth (handler nesting), _failed _err (first
--          handler error pending), _warned
--
-- Spec: docs/physics-plan.md. Test: luajit servers/tests/lua/test_physics.lua

local sqrt, exp, ceil, pi = math.sqrt, math.exp, math.ceil, math.pi
local xpcall, traceback = xpcall, debug.traceback
local tremove = table.remove

local ANCHORS = { hold = true, lerp = true, extrapolate = true }
local SPEC_KEYS = { x = true, y = true, vx = true, vy = true, mass = true }

---@class PhysicsMass
---@field id integer
---@field x number
---@field y number
---@field vx number
---@field vy number
---@field speed number
---@field energy number
---@field stretch number
---@field tied boolean
---@field ax number|nil
---@field ay number|nil
---@field mass number
---@field tie { freq: number|nil, damp: number|nil }|nil
---@field coast number|nil
---@field _world PhysicsWorld|nil
---@field _tx number|nil
---@field _ty number|nil
---@field _tvx number|nil
---@field _tvy number|nil
---@field _prevT number|nil
---@field _gap number|nil
---@field _sx number|nil
---@field _sy number|nil
---@field _st number|nil
---@field _timer number
---@field _fc integer
---@field _frun integer

---@class PhysicsWorld
---@field tie { freq: number, damp: number }
---@field anchor "hold"|"lerp"|"extrapolate"
---@field coast number
---@field rest { speed: number, time: number }
---@field maxDt number
---@field maxGap number
---@field onEvent fun(m: PhysicsMass, kind: string, ctx: any)|nil
---@field masses PhysicsMass[]
---@field _nextId integer
---@field _last number|nil
---@field _ticks integer
---@field _depth integer
---@field _failed boolean
---@field _err any
---@field _warned boolean
local World = {}
World.__index = World

-- printc is an engine global; headless runs (the luajit test) may not define it.
local function warn(msg)
    local pc = rawget(_G, "printc")
    if pc then pc("yellow", "[physics] " .. msg) else print("[physics] " .. msg) end
end

local function isnum(v) return type(v) == "number" end

local function needNumber(what, v, test, why)
    if not isnum(v) or (test and not test(v)) then
        error(("physics: %s must be %s, got %s"):format(what, why or "a number", tostring(v)), 3)
    end
end

local function positive(v) return v > 0 end
local function nonneg(v) return v >= 0 end

--- Create a world. Missing config keys take their default, also inside tie and rest.
---@param cfg table|nil
---@return PhysicsWorld
function World:new(cfg)
    cfg = cfg or {}
    local tie, rest = cfg.tie or {}, cfg.rest or {}
    local w = setmetatable({
        tie = { freq = tie.freq == nil and 2 or tie.freq, damp = tie.damp == nil and 0.5 or tie.damp },
        anchor = cfg.anchor == nil and "lerp" or cfg.anchor,
        coast = cfg.coast == nil and 0.5 or cfg.coast,
        rest = { speed = rest.speed == nil and 0.01 or rest.speed,
                 time = rest.time == nil and 0.25 or rest.time },
        maxDt = cfg.maxDt == nil and 0.005 or cfg.maxDt,
        maxGap = cfg.maxGap == nil and 0.1 or cfg.maxGap,
        onEvent = cfg.onEvent,
        masses = {},
        _nextId = 1, _last = nil, _ticks = 0, _depth = 0, _failed = false, _err = nil, _warned = false,
    }, World)
    if not ANCHORS[w.anchor] then
        error(("physics: anchor must be \"hold\", \"lerp\" or \"extrapolate\", got %s"):format(tostring(w.anchor)), 2)
    end
    needNumber("tie.freq", w.tie.freq, positive, "a number > 0")
    needNumber("tie.damp", w.tie.damp, nonneg, "a number >= 0")
    needNumber("coast", w.coast, positive, "a number > 0")
    needNumber("maxDt", w.maxDt, positive, "a number > 0")
    needNumber("maxGap", w.maxGap, positive, "a number > 0")
    needNumber("rest.speed", w.rest.speed, nonneg, "a number >= 0")
    needNumber("rest.time", w.rest.time, nonneg, "a number >= 0")
    return w
end

-- All events go through here: one place counts handler depth and keeps the
-- first error, so the public method can finish its work before raising it.
local function fire(world, m, kind, ctx)
    local h = world.onEvent
    if not h then return end
    world._depth = world._depth + 1
    local ok, err = xpcall(h, traceback, m, kind, ctx)
    world._depth = world._depth - 1
    if not ok and not world._failed then
        world._failed = true
        world._err = err
    end
end

-- Raised by the outermost public call only; a nested one (a handler calling
-- add) leaves the error for the call that is running the handler.
local function raise(world)
    if world._failed and world._depth == 0 then
        local e = world._err
        world._failed, world._err = false, nil
        error(e, 0)
    end
end

local function member(world, m, what)
    if type(m) ~= "table" or m._world ~= world then
        error(("physics: %s on mass %s, which is not in this world (removed, or another world's)")
            :format(what, type(m) == "table" and tostring(m.id) or tostring(m)), 3)
    end
end

--- Make a mass. Returns it; set cue fields, `tie` and `coast` on it afterwards.
---@param spec { x: number, y: number, vx: number|nil, vy: number|nil, mass: number|nil }
---@param ctx any
---@return PhysicsMass
function World:add(spec, ctx)
    if type(spec) ~= "table" then error("physics: add needs a spec table { x =, y = }", 2) end
    for k in pairs(spec) do
        if not SPEC_KEYS[k] then
            error(("physics: add: unknown spec key %s (spec keys are x, y, vx, vy, mass; set cue fields, `tie` and `coast` on the returned mass)")
                :format(tostring(k)), 2)
        end
    end
    if not isnum(spec.x) then error("physics: add: spec.x is required (a number)", 2) end
    if not isnum(spec.y) then error("physics: add: spec.y is required (a number)", 2) end
    local vx, vy, mass = spec.vx or 0, spec.vy or 0, spec.mass or 1
    if not isnum(vx) or not isnum(vy) or not isnum(mass) then
        error("physics: add: vx, vy and mass must be numbers", 2)
    end
    local speed = sqrt(vx * vx + vy * vy)
    local m = {
        id = self._nextId, x = spec.x, y = spec.y, vx = vx, vy = vy, mass = mass,
        tied = false, speed = speed, energy = 0.5 * mass * speed * speed, stretch = 0,
        _world = self, _timer = 0, _fc = -1, _frun = 0,
    }
    self._nextId = self._nextId + 1
    self.masses[#self.masses + 1] = m
    fire(self, m, "add", ctx)
    raise(self)
    return m
end

--- Tie m to a target stamped t (any clock), or move its target. vx, vy (per
--- second) are the target's own velocity; nil derives it from the change in
--- target over the change in t. The first follow (also after an untie) places
--- the anchor on the target with no glide and velocity 0.
---@param m PhysicsMass
---@param x number
---@param y number
---@param t number
---@param vx number|nil
---@param vy number|nil
function World:follow(m, x, y, t, vx, vy)
    member(self, m, "follow")
    if not isnum(x) or not isnum(y) or not isnum(t) then
        error("physics: follow: x, y and t must be numbers", 2)
    end
    if (vx == nil) ~= (vy == nil) then error("physics: follow: give both vx and vy, or neither", 2) end
    if vx ~= nil and (not isnum(vx) or not isnum(vy)) then error("physics: follow: vx and vy must be numbers", 2) end

    -- warn when follows pile up with no tick: the timer is probably not driving tick
    if m._fc == self._ticks then m._frun = m._frun + 1 else m._frun, m._fc = 1, self._ticks end
    if m._frun == 3 and not self._warned then
        self._warned = true
        warn("follow called 3 times on mass " .. m.id .. " with no tick in between; masses only move in world:tick "
            .. "(is the timer running, and does update call world:tick on source == \"timer\"?)")
    end

    if not m.tied then
        m.tied = true
        m.ax, m.ay = x, y
        local dx, dy = m.x - x, m.y - y
        m.stretch = sqrt(dx * dx + dy * dy)
        m._tx, m._ty, m._tvx, m._tvy = x, y, 0, 0
        m._sx, m._sy, m._st = x, y, self._last
        m._gap, m._prevT, m._timer = 0, t, 0
    else
        local dt = t - m._prevT
        if vx == nil then
            if dt > 0 then vx, vy = (x - m._tx) / dt, (y - m._ty) / dt else vx, vy = 0, 0 end
        end
        m._sx, m._sy, m._st = m.ax, m.ay, self._last
        m._tx, m._ty, m._tvx, m._tvy = x, y, vx, vy
        m._gap = dt > 0 and dt or 0
        m._prevT = t
    end
end

--- Stop following; the mass coasts with the velocity it has. Returns false (no
--- event) if it was not tied.
---@param m PhysicsMass
---@param ctx any
---@return boolean
function World:untie(m, ctx)
    member(self, m, "untie")
    if not m.tied then return false end
    m.tied = false
    m.stretch = 0
    m.ax, m.ay = nil, nil
    m._tx, m._ty, m._tvx, m._tvy = nil, nil, nil, nil
    m._sx, m._sy, m._st, m._prevT, m._gap = nil, nil, nil, nil, nil
    m._timer = 0
    fire(self, m, "untie", ctx)
    raise(self)
    return true
end

-- The anchor of m at time s, and its velocity, under `mode`. No allocation.
local function evalAnchor(m, mode, s, maxGap)
    local tx, ty = m._tx, m._ty
    if mode == "hold" then return tx, ty, 0, 0 end
    local g = m._gap
    if g > maxGap then g = maxGap end
    local el = s - m._st
    if el < 0 then el = 0 end
    if mode == "lerp" then
        if g <= 0 or el >= g then return tx, ty, 0, 0 end
        local sx, sy = m._sx, m._sy
        local p = el / g
        return sx + (tx - sx) * p, sy + (ty - sy) * p, (tx - sx) / g, (ty - sy) / g
    end
    local cap = 1.5 * g
    if cap <= 0 then return tx, ty, 0, 0 end
    local vx, vy = m._tvx, m._tvy
    if el < cap then return tx + vx * el, ty + vy * el, vx, vy end
    return tx + vx * cap, ty + vy * cap, 0, 0
end

--- Advance the world to clock time t. The first call only sets the clock.
--- Allocates nothing unless a handler runs.
---@param t number
---@param ctx any
function World:tick(t, ctx)
    if self._depth > 0 then error("physics: tick called from inside onEvent (not re-entrant)", 2) end
    if not isnum(t) then error("physics: tick: t must be a number", 2) end
    local mode = self.anchor
    if not ANCHORS[mode] then
        error(("physics: world.anchor must be \"hold\", \"lerp\" or \"extrapolate\", got %s"):format(tostring(mode)), 2)
    end
    self._ticks = self._ticks + 1
    local masses = self.masses
    local last = self._last
    if not last then
        self._last = t
        for i = 1, #masses do
            local m = masses[i]
            if m._st == nil and m.tied then m._st = t end
        end
        return
    end
    local dt = t - last
    if dt <= 0 then return end
    self._last = t

    local maxGap = self.maxGap
    local dtc = dt < maxGap and dt or maxGap
    -- the epsilon keeps a ratio like 1.0000000000000002 (clock rounding) from adding a step
    local n = ceil(dtc / self.maxDt - 1e-9)
    if n < 1 then n = 1 end
    local h = dtc / n
    local t0 = t - dtc
    local wtie, wcoast = self.tie, self.coast
    local rest = self.rest
    local restSpeed, restTime = rest.speed, rest.time

    for i = #masses, 1, -1 do
        local m = masses[i]
        local x, y, vx, vy = m.x, m.y, m.vx, m.vy
        if m.tied then
            local mt = m.tie
            local freq = (mt and mt.freq) or wtie.freq
            local damp = (mt and mt.damp) or wtie.damp
            local w = 2 * pi * freq
            local w2, dw = w * w, 2 * damp * w
            local ax, ay
            for k = 1, n do
                local avx, avy
                ax, ay, avx, avy = evalAnchor(m, mode, t0 + k * h, maxGap)
                vx = vx + (-w2 * (x - ax) - dw * (vx - avx)) * h
                vy = vy + (-w2 * (y - ay) - dw * (vy - avy)) * h
                x = x + vx * h
                y = y + vy * h
            end
            m.ax, m.ay = ax, ay
            local dx, dy = x - ax, y - ay
            m.stretch = sqrt(dx * dx + dy * dy)
        else
            local decay = exp(-h / (m.coast or wcoast))
            for _ = 1, n do
                vx = vx * decay
                vy = vy * decay
                x = x + vx * h
                y = y + vy * h
            end
        end
        m.x, m.y, m.vx, m.vy = x, y, vx, vy
        local speed = sqrt(vx * vx + vy * vy)
        m.speed = speed
        m.energy = 0.5 * m.mass * speed * speed

        if not m.tied then
            if speed < restSpeed then m._timer = m._timer + dtc else m._timer = 0 end
            if m._timer >= restTime then
                fire(self, m, "rest", ctx)
                fire(self, m, "remove", ctx)
                tremove(masses, i)
                m._world = nil
            end
        end
    end
    raise(self)
end

--- "remove" for every mass present now (no "untie", no "rest"), emptying the world.
---@param ctx any
function World:clear(ctx)
    if self._depth > 0 then error("physics: clear called from inside onEvent (not re-entrant)", 2) end
    local masses = self.masses
    for i = #masses, 1, -1 do
        local m = masses[i]
        fire(self, m, "remove", ctx)
        tremove(masses, i)
        m._world = nil
    end
    raise(self)
end

return { World = World }
