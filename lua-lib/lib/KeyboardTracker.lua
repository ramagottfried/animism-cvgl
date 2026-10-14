-- File: lib/KeyboardTracker.lua
-- A class for tracking the state of pressed keys, like from a MIDI keyboard.

---@class KeyboardTrackerInput  note event; each key may be given nested or as the flat OSC address
---@field key? number  also `["/key"]`
---@field vel? number  also `["/vel"]`; 0 is note off
---@field voice? any  also `["/voice"]`
---@field time? number  also `["/time"]` (default 0)
---@field dx? {ms?: number}  also `["/dx/ms"]`
---@field num? {down?: number}  also `["/num/down"]`
---@class KeyboardTrackerHeld  parallel lists, one entry per held note
---@field time number[]
---@field key number[]
---@field vel number[]
---@field elapsed number[]  seconds since note on
---@field voice any[]
---@field dx_ms number[]
---@class KeyboardTrackerEvent : KeyboardTrackerHeld
---@field ["/event/noteOn"]? {key: number, vel: number, voice: any, dx_ms: number?}
---@field ["/event/noteOff"]? {key: number, vel: number, elapsed: number, voice: any, dx_ms: number?}
---@field ["/num/down"]? number
---@class KeyboardTracker
---@field log table<string, {key: number, vel: number, time: number?, elapsed: number, voice: any, dx_ms: number?}>  held notes by "/voice"
---@field startTime number  time of the first event seen
local KeyboardTracker = {}
KeyboardTracker.__index = KeyboardTracker

--- Creates a new KeyboardTracker instance.
-- @return KeyboardTracker
---@return KeyboardTracker
function KeyboardTracker:new()
    local self = setmetatable({}, KeyboardTracker)
    self.log = {} -- Holds the state of currently pressed keys
    self.startTime = 0
    return self
end

--- Processes incoming note events and updates the tracker's state.
-- @param input table A table containing note data, e.g., {["/key"]=60, ["/vel"]=100, ["/voice"]=1, ["/time"]=12.3}
-- @return table An output table containing event info and a list of currently held notes.
---@param input KeyboardTrackerInput
---@return KeyboardTrackerEvent
function KeyboardTracker:track(input)
    -- Sanitize input: Gracefully handle both nested (`input.key`) and flat (`input["/key"]`) formats.
    -- This makes the class robust and reusable in any context.
    local key   = input.key   or input["/key"]
    local vel   = input.vel   or input["/vel"]
    local voice = input.voice or input["/voice"]
    local time  = input.time  or input["/time"] or 0
    local dx_ms = (input.dx and input.dx.ms) or input["/dx/ms"]
    local num_down = (input.num and input.num.down) or input["/num/down"]

    local out = { time = {}, key = {}, vel = {}, elapsed = {}, voice = {}, dx_ms = {} }

    if time ~= nil then
        if self.startTime == 0 then
            self.startTime = time
        end
    end

    if vel > 0 then -- Note On
        local voice_id = "/" .. tostring(voice)
        self.log[voice_id] = {
            key = key,
            vel = vel,
            time = time,
            elapsed = 0,
            voice = voice,
            dx_ms = dx_ms
        }
        out["/event/noteOn"] = {
            key = key,
            vel = vel,
            voice = voice,
            dx_ms = dx_ms
        }
    else -- Note Off
        local voice_id = "/" .. tostring(voice)
        local prev = self.log[voice_id]
        if prev then
            out["/event/noteOff"] = {
                key = key,
                vel = 0,
                elapsed = time - prev.time,
                voice = voice,
                dx_ms = dx_ms
            }
            self.log[voice_id] = nil
        end
    end

    -- Populate the list of currently held notes
    for _, v in pairs(self.log) do
        local i = #out.time + 1
        out.time[i] = v.time
        out.key[i] = v.key
        out.vel[i] = v.vel
        out.elapsed[i] = time - v.time -- Always calculate fresh elapsed time
        out.voice[i] = v.voice
        out.dx_ms[i] = v.dx_ms
    end

    out["/num/down"] = num_down
    return out
end

--- Returns a list of currently held notes with their elapsed times.
-- @param now number The current time to calculate elapsed time against.
-- @return table A table containing lists of note properties.
---@param now number  current time, in the same units as the `time` given to `track`
---@return KeyboardTrackerHeld
function KeyboardTracker:getElapsed(now)
    local out = {
        time = {},
        key = {},
        vel = {},
        elapsed = {},
        voice = {},
        dx_ms = {}
    }
    for _, v in pairs(self.log) do
        local i = #out.time + 1
        out.time[i] = v.time
        out.key[i] = v.key
        out.vel[i] = v.vel
        out.elapsed[i] = now - v.time
        out.voice[i] = v.voice
        out.dx_ms[i] = v.dx_ms
    end

    return out
end

return KeyboardTracker