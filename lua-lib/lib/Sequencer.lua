-- File: lib/Sequencer.lua
-- A class for creating and managing time-based event sequences.

local lib_table = require("lib.table")
local lib_vector = require("lib.vector")

---@class Sequencer
local Sequencer = {}
Sequencer.__index = Sequencer

--- A table of options for configuring a sequence loop.
---@alias SequencerLoopMapping table
---@field scalar? number An optional multiplier for the loop's duration. Defaults to 1.
---@field callback? fun(seq: Sequencer, mapping: SequencerLoopMapping) An optional function called once when the loop starts.


-- t table to sort
---@param t table
---@return number[]
local function getSortedTimes(t)
    local a = {}
    for n, v in pairs(t) do
        if type(n) == 'number' then table.insert(a, n) end
    end
    table.sort(a)
    return a
end

--- Sorts the time keys and prepares the sequence for lookups.
-- does sort and recursive metatable assignment
function Sequencer:init()
    self.sortedTimes = getSortedTimes(self.times)
    lib_vector.setMetatable(self.times)
    self.last_idx = 1
    self.last_time = -1
end

--- Finds the index of the event just before or at the given time.
---@param seqTimes number[] A sorted array of time points.
---@param time number The time to look up.
---@return number|nil The index of the event, -1 if before the first event, or nil if not found.
local function seqLookup(seqTimes, time)
    local n = #seqTimes
    if n == 0 or time < seqTimes[1] then
        return -1
    end

    for i = 1, n do
        -- If it's the last event, or if the time falls between this event and the next
        if i == n or (time >= seqTimes[i] and time < seqTimes[i + 1]) then
            return i
        end
    end

    return nil -- Should not be reached with correct logic
end


--- Calculates the phase (0-1) of a time `t` between a start time `a` and an end time `b`.
---@param a number Start time.
---@param b number End time.
---@param t number Current time.
---@return number The calculated phase.
local function getPhase(a,b,t)
    return (t-a) / (b-a)
end

--- Gets the event data for a given index and time, calculating phase without deep compying.
---@param _idx number The index in the `sortedTimes` array.
---@param t number The current time for phase calculation.s
---@return table|{val: table, phase: number}|nil The event data, possibly with phase information.
function Sequencer:getEventsFast(_idx, t)
    local seq_time = self.sortedTimes[_idx]
    local event = self.times[seq_time] 
    
    if type(event) == 'table' then
        -- Fast path: single event with duration
        if event.dur ~= nil then
             -- No table creation if we can avoid it, but we need to return phase
             -- We return a lightweight wrapper to avoid modifying the original event
             return {
                val = event,
                phase = getPhase(seq_time, seq_time + event.dur, t)
             }
        elseif self.sortedTimes[_idx+1] ~= nil then
             -- Calculate phase to next event
             return {
                val = event,
                phase = getPhase(seq_time, self.sortedTimes[_idx+1], t)
             }
        end
    end

    return event
end

--- Gets the event data for a given index and time, calculating phase (Legacy DeepCopy version).
---@param _idx number The index in the `sortedTimes` array.
---@param t number The current time for phase calculation.s
---@return table|{val: table, phase: number}|nil The event data, possibly with phase information.
function Sequencer:getEvents(_idx, t)
    local seq_time = self.sortedTimes[_idx]
    local event = lib_table.deepCopy(self.times[seq_time])
    
    if type(event) == 'table' then
        if #event > 0 then
            for i,v in ipairs(event) do
                if type(v) == 'table' then
                    if v.dur ~= nil then
                        v.phase = getPhase(seq_time, seq_time + v.dur, t)
                        v.idx = i
                    end
                end
            end
        end

        if event.dur ~= nil then
            return {
                val = event,
                phase = getPhase(seq_time, seq_time + event.dur, t)
            }
        elseif self.sortedTimes[_idx+1] ~= nil then
            return {
                val = event,
                phase = getPhase(seq_time, self.sortedTimes[_idx+1], t)
            }
        end
    end

    return event
end

--- High-performance stateful update for 1000Hz polling.
--- Uses internal state (last_idx) to avoid O(N) lookup.
---@param t number The current time.
---@return {idx: number, event: table}|nil
function Sequencer:update(t)
    -- Reset if time went backwards (looping)
    if t < self.last_time then
        self.last_idx = 1
    end
    self.last_time = t

    local n = #self.sortedTimes
    if n == 0 then return nil end

    -- Check if we haven't started yet
    if t < self.sortedTimes[1] then
        return nil 
    end

    -- Fast forward index if needed (e.g. slight time jump or catch up)
    while self.last_idx < n and t >= self.sortedTimes[self.last_idx + 1] do
        self.last_idx = self.last_idx + 1
    end
    
    -- Also handle case where we might have jumped backwards significantly but not t < last_time logic? 
    -- (Unlikely in standard playback, but safe to check if current index is ahead of time)
    while self.last_idx > 1 and t < self.sortedTimes[self.last_idx] do
         self.last_idx = self.last_idx - 1
    end

    -- Get event without allocation overhead if possible
    local event = self:getEventsFast(self.last_idx, t)
    
    return {
        idx = self.last_idx,
        event = event
    }
end


--- Looks up and interpolates between events at a given time.
---@param t number The lookup time.
---@param easeFn? function|string An easing function or the name of one in the event table.
function Sequencer:lookupInterp(t, easeFn)
    local idx = seqLookup(self.sortedTimes, t)
    if idx == -1 then
        return {
            idx = idx,
            err = "nothing here"
        }
    else
        local event = self:getEvents(idx, t)
        if event.phase and self.sortedTimes[idx+1] then
            local ph = event.phase
            local org_ph = ph
            if easeFn ~= nil then
                if event.val[easeFn] ~= nil then
                    local fn = event.val[easeFn]
                    if type(fn) == 'function'then
                        ph = fn(event.phase)
                        event.val.EasedPhase = ph
                    end
                elseif type(easeFn) == 'function' then
                    ph = easeFn(event.phase)
                    event.val.EasedPhase = ph
                end
            end
            event = lib_vector.interpolate(event.val, lib_table.deepCopy(self.times[ self.sortedTimes[idx+1] ]), ph )
            event.phase = org_ph
        end
        return {
            idx = idx,
            event = event
        }
    end
end

--- Recursively traverses a table and calls any functions it finds, replacing them with their return values.
---@param tab table The table to process.
---@param args any Optional arguments to pass to the functions.
---@return table A new table with functions resolved.
local function callAllFunctions(tab, args)
    local out = {}
    for k, v in pairs(tab) do
        if type(v) == 'function' then
            out[k] = v(args)
        elseif type(v) == 'table' then
            out[k] = callAllFunctions(v)
        else
            out[k] = v
        end
    end
    return out
end

--- lookupInterpClipTime clips time to length of sequence
--- @param t number time
--- @param easeFn? function|string optional easing function as function or string key to find in seq table
--- @return table|nil The resulting event table after interpolation and clipping, or nil.
function Sequencer:lookupInterpClipTime(t, easeFn)
    local event = nil
    local inBounds = t < self:duration()
    if inBounds or not self.endSent then
        event = self:lookupInterp(t, easeFn).event
        if event then event = callAllFunctions(event) end
    end
    self.endSent = not inBounds
    return event
end

--[[
A truthy value that triggers the loop.
    optional mapping.scalar sets scalar for loop duration
    optional mapping.callback function is called when loop starts,
        to allow capture of new vars, or lock random values
        or set new values in sequence
        signature: function (_seq, mapping)
--]]
--- Triggers a one-shot loop over the sequencer's duration.
---@param mapping SequencerLoopMapping|any A truthy value that triggers the loop. If it's a table, it can contain loop options.
---@param t number The current time, used to start the loop.s
---@return table|nil The event for the current time in the loop, or nil if the loop has ended.
function Sequencer:triggerLoopLock(mapping, t)

    if self.lock_loop == 0 then
        if mapping then
            self.lock_loop = 1
            self.loop_start_time = t

            -- Safely access mapping properties only if it's a table
            if type(mapping) == 'table' then
                self.loop_scalar = mapping.scalar or 1
                if mapping.callback then
                    mapping.callback(self, mapping)
                end
            else
                -- Default behavior for non-table trigger values
                self.loop_scalar = 1
            end
        end
    end

    local elapsed_t = t - self.loop_start_time
    if self.lock_loop == 1 then
        local loop_dur = self:duration() * self.loop_scalar
        local scaled_t = elapsed_t / loop_dur
        
        -- If the loop has completed, reset and return nil.
        if scaled_t > 1 then
            self.lock_loop = 0
            return nil
        end

        local event = self:lookupInterpClipTime(scaled_t * self:duration(), "easeFn")
        if event then event.scaled_t = scaled_t end
        if not event then self.lock_loop = 0 end
        return event
    end

    return nil
end

--- Looks up an event and retriggers the sequence from time 0 when it ends.
---@param elapsed number The total elapsed time.
---@return table|nil The event for the current time in the retriggering sequence.
function Sequencer:lookupInterpTimeClipRetrigger(elapsed, easeFn, force_retrigger)
    local event = nil
    if self.retrigger or force_retrigger then
        self.start_time = elapsed
        self.retrigger = false
    end

    event = self:lookupInterpClipTime(elapsed - self.start_time, easeFn)
    
    if not event then self.retrigger = true end
    
    return event
end

--- lookup function looks up into sequence
---@param t number time to lookup
---@return {idx: number, event: (table|{val: table, phase: number}|nil), err?: string} A table containing the event and its index.
function Sequencer:lookup(t)
    local idx = seqLookup(self.sortedTimes, t)
    if idx == -1 then
        return {
            idx = idx,
            err = "nothing here"
        }
    else
        return {
            idx = idx,
            event = self:getEvents(idx, t)
        }
    end
end

--- Returns the number of events in the sequence.
---@return number
function Sequencer:length()
    return #self.sortedTimes
end

--- Returns the total duration of the sequence.
--- Considers the `dur` property of the last event if it exists.
---@return number
function Sequencer:duration()
    if #self.sortedTimes == 0 then return 0 end
    local lastTime = self.sortedTimes[#self.sortedTimes]
    local lastEvent = self.times[lastTime]
    if lastEvent and lastEvent.dur then
        return lastTime + lastEvent.dur
    end
    return lastTime
end

---@param o? table An optional table of sequence data, e.g., { times = { ... } }
---@return Sequencer
function Sequencer:new(o)
    local self = setmetatable(o or {}, Sequencer)

    self.sortedTimes = self.sortedTimes or {}
    self.times = self.times or {}

    -- Instance-specific state variables
    self.endSent = false
    self.lock_loop = 0
    self.loop_scalar = 1
    self.loop_start_time = 0
    self.retrigger = true
    self.start_time = 0
    
    self.last_idx = 1
    self.last_time = -1

    return self
end



-- phrase language sequencer

--- Looks up a character in a phrase based on phase and returns a corresponding event from a language definition.
---@param phase number The phase (0-1) through the phrase.
---@param phrase string The string to read from.
---@param langDef table A map of characters to functions that generate events.
---@param args any Arguments to pass to the event-generating function.
---@return {event: any, char: string, phase: number, idx: number} | {err: string}
function Sequencer:phraseLangLookup(phase, phrase, langDef, args)
    local ph = 1 + (phase * string.len(phrase))
    local char_idx = math.floor(ph)
    local char = phrase:sub(char_idx, char_idx )
    local case = langDef[char]
    if case then
        return {
            event = case(args),
            char = char,
            phase = ph - char_idx,
            idx = char_idx
        }
    elseif langDef.default then
        return {
            event = langDef.default(args),
            char = char,
            phase = ph - char_idx,
            idx = char_idx
        }
    end
    
    return {
        err = "?"
    }
end

--- Looks up a character in a phrase by index and returns a corresponding event.
---@param idx number The index to look up (1-based, wraps around).
---@param phrase string The string to read from.
---@param langDef table A map of characters to functions that generate events.
---@param args any Arguments to pass to the event-generating function.
---@return {event: any, char: string} | {err: string}
function Sequencer:phraseLangLookupIDX(idx, phrase, langDef, args)
    local char_idx = 1 + ((idx - 1) % string.len(phrase))
    local char = phrase:sub(char_idx, char_idx )
    local case = langDef[char]
    if case then
        return {
            event = case(args),
            char = char
        }
    elseif langDef.default then
        return {
            event = langDef.default(args),
            char = char
        }
    end

    return {
        err = "?"
    }
end

--- Creates a sequence from an array of event tables.
---@param event_array table[] An array of tables, where each table is an event.
---@param time_key_name string|nil The name of the key within each event table that holds the time value. Defaults to "time".
---@return Sequencer The sequence instance, for chaining.
function Sequencer:from_array(event_array, time_key_name)
    time_key_name = time_key_name or "time"

    for _, event in ipairs(event_array) do
        -- Make a shallow copy to avoid modifying the original input array's tables
        local event_copy = {}
        for k, v in pairs(event) do
            event_copy[k] = v
        end

        local t = event_copy[time_key_name]
        if t ~= nil and type(t) == 'number' then
            event_copy[time_key_name] = nil -- Remove the time key from the event data itself
            self.times[t] = event_copy
        end
    end

    self:init() -- Finalize the sequence
    return self -- Allow chaining
end


return Sequencer
