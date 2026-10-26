-- File: lib/DataTracker.lua
-- Tracks a stream of numeric values (controllers, analysis, anything): history, smoothing, velocity and acceleration.
--
-- Values (e.g. controller events) arrive irregularly, so everything is time-based (seconds), not
-- per-event. `push` records a new value; `tick` advances the smoothing between events,
-- so the smoothed value keeps gliding and velocity decays to 0 once the control stops.
-- Call `tick` every update for that; without it the tracker only moves on `push`.

---@class DataTrackerConfig
---@field size? integer  history length, in pushes (default 64)
---@field smooth? number  time constant of the smoothed value, seconds (default 0.05); 0 = no smoothing
---@field velSmooth? number  time constant of the velocity, seconds (default 0.05); 0 = no smoothing
---@field initial? number  starting value (default 0)
---@field time? number  starting time, e.g. cueTime (default 0)
---@field gap? number  seconds without a push that end a gesture (default 0.25)
---@field onGesture? fun(tr: DataTracker, phase: "start"|"move"|"end", ctx: any)  called on each push ("start"/"move") and on the tick that ends a gesture ("end"); `ctx` is whatever that push/tick was given, e.g. the cue's output bundle
---@field name? string  label for callbacks and prints; a Bank sets it to the tracker's key
---@class DataTracker
---@field value number  last raw value pushed
---@field smoothed number  value after one-pole smoothing
---@field velocity number  rate of change of `smoothed`, units/s, itself smoothed
---@field accel number  rate of change of `velocity`, units/s^2
---@field rate number  raw rate between the last two pushes, units/s (holds until the next push)
---@field time number  time of the last push
---@field lastTick number  time `smoothed` was last advanced
---@field count integer  pushes so far
---@field gesture "start"|"move"|"end"|nil  what happened this update: a push after a quiet gap, a push within a gesture, or the tick where the gap ran out; nil otherwise
---@field active boolean  true from a gesture's start until its end
---@field gap number
---@field gestureCount integer  gestures started so far
---@field gestureStart number  time the current (or last) gesture started
---@field onGesture? fun(tr: DataTracker, phase: "start"|"move"|"end", ctx: any)
---@field name? string
---@field bank? DataTrackerBank  the bank that created it, e.g. `tr.bank.device` in a callback
---@field gestureFrom number  value the current (or last) gesture started from (the value before its first push; the first push itself for the very first gesture)
---@field size integer
---@field smooth number
---@field velSmooth number
---@field history {value: number[], time: number[]}  ring buffers, `head` is the newest slot
---@field head integer
local DataTracker = {}
DataTracker.__index = DataTracker

-- One-pole coefficient for a time constant `tau` over `dt` seconds; independent of frame rate.
local function coef(dt, tau)
    if tau <= 0 then return 1 end
    return 1 - math.exp(-dt / tau)
end

--- Creates a new DataTracker instance.
---@param config? DataTrackerConfig
---@return DataTracker
function DataTracker:new(config)
    config = config or {}
    local tr = setmetatable({}, DataTracker)

    tr.size = config.size or 64
    tr.smooth = config.smooth or 0.05
    tr.velSmooth = config.velSmooth or 0.05

    local v = config.initial or 0
    local t = config.time or 0
    tr.value = v
    tr.smoothed = v
    tr.velocity = 0
    tr.accel = 0
    tr.rate = 0
    tr.time = t
    tr.lastTick = t
    tr.count = 0
    tr.history = { value = {}, time = {} }
    tr.head = 0
    tr.gap = config.gap or 0.25
    tr.gesture = nil
    tr.active = false
    tr.gestureCount = 0
    tr.gestureStart = t
    tr.gestureFrom = v
    tr.onGesture = config.onGesture
    tr.name = config.name

    return tr
end

--- Advances smoothing, velocity and acceleration to time `t`, toward the last pushed value.
--- Also ends the gesture once `gap` seconds pass without a push: `gesture` is "end" for
--- that one tick. A tick at the same time as the last one changes nothing, so a push and
--- a tick in the same update keep the push's "start"/"move".
---@param t number  current time in seconds, e.g. cueTime
---@param ctx? any  passed to `onGesture`, e.g. the cue's output bundle for this call
---@return number smoothed
function DataTracker:tick(t, ctx)
    local dt = t - self.lastTick
    if dt <= 0 then return self.smoothed end
    self.lastTick = t

    self.gesture = nil
    if self.active and t - self.time >= self.gap then
        self.active = false
        self.gesture = "end"
        if self.onGesture then self.onGesture(self, "end", ctx) end
    end

    local prevSmoothed = self.smoothed
    self.smoothed = prevSmoothed + (self.value - prevSmoothed) * coef(dt, self.smooth)

    local prevVel = self.velocity
    local vel = (self.smoothed - prevSmoothed) / dt
    self.velocity = prevVel + (vel - prevVel) * coef(dt, self.velSmooth)
    self.accel = (self.velocity - prevVel) / dt

    return self.smoothed
end

--- Records a new value at time `t`, then ticks to `t`.
---@param v number
---@param t number  current time in seconds, e.g. cueTime
---@param ctx? any  passed to `onGesture`, e.g. the cue's output bundle for this call
---@return DataTracker self
function DataTracker:push(v, t, ctx)
    -- a push past the gap starts a new gesture even if no tick has ended the old one
    local starting = not self.active or t - self.time >= self.gap
    if starting then
        self.gestureCount = self.gestureCount + 1
        self.gestureStart = t
        self.gestureFrom = self.count == 0 and v or self.value  -- nothing real before the first push
    end

    if self.count == 0 then
        -- first value: start from it rather than gliding up from `initial`
        self.smoothed = v
        self.lastTick = t
    else
        local dt = t - self.time
        if dt > 0 then self.rate = (v - self.value) / dt end
    end

    self.head = self.head % self.size + 1
    self.history.value[self.head] = v
    self.history.time[self.head] = t
    self.count = self.count + 1
    self.value = v
    self.time = t

    self:tick(t, ctx)
    self.active = true
    self.gesture = starting and "start" or "move"
    if self.onGesture then self.onGesture(self, self.gesture, ctx) end
    return self
end

--- Seconds since the current (or last) gesture started.
---@param t number  current time
---@return number
function DataTracker:gestureTime(t)
    return t - self.gestureStart
end

--- Change in value since the current (or last) gesture started.
---@return number
function DataTracker:gestureDelta()
    return self.value - self.gestureFrom
end

--- The n-th previous raw value: 0 is the latest, 1 the one before. nil past the history.
---@param n? integer  (default 1)
---@return number?
function DataTracker:prev(n)
    n = n or 1
    if n >= math.min(self.count, self.size) then return nil end
    local i = (self.head - 1 - n) % self.size + 1
    return self.history.value[i]
end

--- Change between the latest push and the one before (0 before two pushes).
---@return number
function DataTracker:delta()
    local p = self:prev(1)
    return p and (self.value - p) or 0
end

--- Absolute smoothed velocity.
---@return number
function DataTracker:speed()
    return math.abs(self.velocity)
end

--- Seconds since the last push.
---@param t number  current time
---@return number
function DataTracker:idle(t)
    return t - self.time
end

--- Calls f(value, time, age) over the last `n` pushes, newest first; age 0 is the latest.
---@param n? integer  (default: all held)
---@param f fun(value: number, time: number, age: integer)
function DataTracker:each(n, f)
    local held = math.min(self.count, self.size)
    n = math.min(n or held, held)
    for age = 0, n - 1 do
        local i = (self.head - 1 - age) % self.size + 1
        f(self.history.value[i], self.history.time[i], age)
    end
end

--- Mean of the last `n` raw values (default: all held). Returns `value` before any push.
---@param n? integer
---@return number
function DataTracker:mean(n)
    local sum, k = 0, 0
    self:each(n, function(v) sum = sum + v; k = k + 1 end)
    return k > 0 and sum / k or self.value
end

--- Min and max of the last `n` raw values (default: all held).
---@param n? integer
---@return number min, number max
function DataTracker:range(n)
    local lo, hi = self.value, self.value
    self:each(n, function(v)
        if v < lo then lo = v end
        if v > hi then hi = v end
    end)
    return lo, hi
end

--- Min and max of raw values pushed within the last `seconds`, as of time `t`.
---@param seconds number
---@param t number  current time
---@return number min, number max
function DataTracker:rangeWithin(seconds, t)
    local lo, hi = self.value, self.value
    local held = math.min(self.count, self.size)
    for age = 0, held - 1 do
        local i = (self.head - 1 - age) % self.size + 1
        if t - self.history.time[i] > seconds then break end
        local v = self.history.value[i]
        if v < lo then lo = v end
        if v > hi then hi = v end
    end
    return lo, hi
end

--- Clears history and motion, keeping config. The value restarts at `v` (default: current value).
---@param v? number
---@param t? number  (default: last tick)
function DataTracker:reset(v, t)
    v = v or self.value
    t = t or self.lastTick
    self.value, self.smoothed = v, v
    self.velocity, self.accel, self.rate = 0, 0, 0
    self.time, self.lastTick = t, t
    self.count, self.head = 0, 0
    self.history = { value = {}, time = {} }
    self.gesture, self.active = nil, false
    self.gestureStart, self.gestureFrom = t, v
end


---@class DataTrackerBank
---@field trackers table<string, DataTracker>  by control name
---@field config? DataTrackerConfig  used for trackers created on first push
---@field device? string  set by newMidi: the "/midi/device" this bank accepts
---@field raw? boolean  set by newMidi: track "/midi/value" instead of "/midi/normalized"
---@field addresses? string[]  set by newOsc: the OSC addresses this bank tracks
local Bank = {}
Bank.__index = Bank
DataTracker.Bank = Bank

--- A set of DataTrackers keyed by name (control, address, feature...), created on first push.
---@param config? DataTrackerConfig  shared by every tracker it creates
---@return DataTrackerBank
function Bank:new(config)
    local bank = setmetatable({}, Bank)
    bank.trackers = {}
    bank.config = config
    return bank
end

--- A bank fed by one MIDI device: `update` pushes only events whose "/midi/device" is
--- `device` (the config key, e.g. "Faderfox EC4"), so every event can go to every bank.
---@param device string
---@param config? DataTrackerConfig  shared by every tracker it creates
---@param opts? {raw?: boolean}  raw: track "/midi/value" instead of "/midi/normalized"
---@return DataTrackerBank
function Bank:newMidi(device, config, opts)
    local bank = Bank:new(config)
    bank.device = device
    bank.raw = opts and opts.raw
    return bank
end

--- A bank fed by OSC: `update` pushes each of `addresses` present in an "osc" event.
---@param addresses string[]
---@param config? DataTrackerConfig  shared by every tracker it creates
---@return DataTrackerBank
function Bank:newOsc(addresses, config)
    local bank = Bank:new(config)
    bank.addresses = addresses
    return bank
end

--- The tracker for `name`, created if missing.
---@param name string
---@param config? DataTrackerConfig  overrides the bank's config, on creation only
---@return DataTracker
function Bank:get(name, config)
    local tr = self.trackers[name]
    if not tr then
        tr = DataTracker:new(config or self.config)
        tr.name = name
        tr.bank = self
        self.trackers[name] = tr
    end
    return tr
end

---@param name string
---@param v number
---@param t number
---@param ctx? any  passed to `onGesture`, e.g. the cue's output bundle for this call
---@return DataTracker
function Bank:push(name, v, t, ctx)
    return self:get(name):push(v, t, ctx)
end

--- Ticks every tracker to `t`; gesture ends fire each tracker's `onGesture`.
---@param t number
---@param ctx? any  passed to `onGesture`, e.g. the cue's output bundle for this call
function Bank:tick(t, ctx)
    for _, tr in pairs(self.trackers) do tr:tick(t, ctx) end
end

--- One call per cue update: pushes `event` if it is this bank's (a "midi" event from its
--- device, or an "osc" event, for banks made by newMidi / newOsc), then ticks to `t`.
--- Callbacks run inside this call, so `ctx` can be this update's output bundle: what they
--- add is sent with it. Pass it on every call; the app clears the bundle between calls.
---@param event cvgl.MapOSC
---@param t number  e.g. cueTime
---@param source cvgl.CueSource
---@param ctx? any  passed to `onGesture`, e.g. the cue's output bundle for this call
function Bank:update(event, t, source, ctx)
    if source == "midi" and self.device then
        self:pushMidi(event, t, nil, ctx)
    elseif source == "osc" and self.addresses then
        self:pushOsc(event, t, self.addresses, ctx)
    end
    self:tick(t, ctx)
end


-- Format adapters ------------------------------------------------------------
-- Everything above takes plain numbers. These only pull (name, value) pairs out of
-- a cvgl.MapOSC event and push them into a bank.

--- Pushes a MIDI event (cc, note, nrpn or rpn). The name is the device map's "/midi/name"
--- when it has one, else "ch<channel>/<type><number>" from "/midi/type" and its number
--- field, e.g. "ch1/cc7", "ch1/note60", "ch1/nrpn130". With `opts.device` the name is
--- prefixed "<device>/", so two devices that both map "knob_1" get separate trackers.
--- The value is "/midi/normalized" (0..1), or "/midi/value" (raw) with `opts.raw` (default:
--- the bank's `raw`). A bank made by newMidi ignores events from other devices.
--- Returns the tracker and its name, or nil if the event is ignored or has no value or name.
---@param event cvgl.MapOSC
---@param t number
---@param opts? {raw?: boolean, device?: boolean}
---@param ctx? any  passed to `onGesture`, e.g. the cue's output bundle for this call
---@return DataTracker?, string?
function Bank:pushMidi(event, t, opts, ctx)
    opts = opts or {}
    if self.device and event:get("/midi/device", nil) ~= self.device then return nil end
    local raw = opts.raw
    if raw == nil then raw = self.raw end
    local v = event:get(raw and "/midi/value" or "/midi/normalized", nil)
    if type(v) ~= "number" then return nil end

    local name = event:get("/midi/name", nil)
    if not name then
        local kind = event:get("/midi/type", nil)
        local num = kind and event:get("/midi/" .. kind, nil)
        if not num then return nil end
        name = "ch" .. event:get("/midi/channel", 0) .. "/" .. kind .. num
    end
    if opts.device then name = event:get("/midi/device", "?") .. "/" .. name end
    return self:push(name, v, t, ctx), name
end

--- Pushes every listed OSC address present in `event`, named by its address. An
--- address with several values pushes each as "<address>/<i>" (1-based), so "/xy"
--- gives "/xy/1" and "/xy/2". Non-numbers are skipped. Returns the number pushed.
---@param event cvgl.MapOSC
---@param t number
---@param addresses string[]
---@param ctx? any  passed to `onGesture`, e.g. the cue's output bundle for this call
---@return integer
function Bank:pushOsc(event, t, addresses, ctx)
    local n = 0
    for _, addr in ipairs(addresses) do
        if event:exists(addr) then
            local v = event:get(addr)
            if type(v) == "number" then
                self:push(addr, v, t, ctx); n = n + 1
            elseif type(v) == "table" then
                for i, x in ipairs(v) do
                    if type(x) == "number" then self:push(addr .. "/" .. i, x, t, ctx); n = n + 1 end
                end
            end
        end
    end
    return n
end

return DataTracker
