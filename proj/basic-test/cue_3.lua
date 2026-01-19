local status, Sequencer = pcall(require, "lib.Sequencer")
if not status then
    print("Error loading lib.Sequencer: " .. tostring(Sequencer))
    Sequencer = nil
end

local lib = require("lib.utils")

local cue = {}
cue.last_idx = -1

-- Create a sequencer instance
local seq = Sequencer:new()

-- Define a rhythmic pattern (times in seconds)
-- Simple 16th note pattern at 120 BPM (0.125s per step)
local step = 0.1
local pattern = {
    { time = 0 * step, note = 60, amp = 0.5 },
    { time = 1 * step, note = 60, amp = 0.2 },
    { time = 2 * step, note = 64, amp = 0.3 },
    { time = 3 * step, note = 60, amp = 0.2 },
    { time = 4 * step, note = 67, amp = 0.4 },
    { time = 5 * step, note = 60, amp = 0.2 },
    { time = 6 * step, note = 64, amp = 0.3 },
    { time = 7 * step, note = 72, amp = 0.2 },
}

-- Load pattern into sequencer
seq:from_array(pattern, "time")

-- Loop duration
local loopDur = 8 * step

function cue.init(outputBundle, stateBundle, pieceTime)
    print("Sequencer Test Cue Initialized (Cue 3).")
    outputBundle:set({
        ["/mask/enable"] = 1,
        ["/mask/color"] = {0, 1, 1, 0.3}, -- Cyan
        ["/mask/invert"] = 0
    })
end


function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    
    if source == "timer" then
        -- Update sequencer (looping)
        local t = cueTime % loopDur
        local res = seq:update(t)

        if res then
            -- Only trigger if we haven't triggered this index yet
            if cue.last_idx ~= res.idx then
                cue.last_idx = res.idx
                
                local evt = res.event
                if evt.val then evt = evt.val end -- Unwrap if in wrapper
                
                -- Calculate Future Timestamp for Jitter-Free Playback
                -- We schedule the event 100ms in the future.
                -- SC will receive it, see the timestamp, and wait efficiently.
                local latency = 0.
                local ts = sc:timestamp(latency)
                
                -- Get a fresh ID (0.5s duration hint)
                local id = sc:nextID("seq_grain", 1) 

                -- Allocate buffers for the grain (envSynth requires them)
                -- This will fail gracefully if pool is full (returns -1), but now we trigger sparingly (8Hz).
                local freqBufID = sc:allocBuffer(id)
                local durBufID = sc:allocBuffer(id)
                local interpBufID = sc:allocBuffer(id)

                if freqBufID > 1 and durBufID > 1 and interpBufID > 1 then
                    -- Fill buffers with simple data
                    outputBundle:add("/sc/01/b_setn", freqBufID, 0, 4, {lib.mtof(evt.note), lib.mtof(evt.note+2), lib.mtof(evt.note+4), lib.mtof(evt.note+5)})
                    outputBundle:add("/sc/02/b_setn", durBufID, 0, 4, {0.1, 0.01, 0.01, 0.01}) 
                    outputBundle:add("/sc/03/b_setn", interpBufID, 0, 4, {0, 0., 0.0, 0})

                    -- Send Note using envSynth (which has doneAction: 2)
                    outputBundle:add("/sc/04/s_new", "envSynth", id, 0, 1, 
                                     "valBuf", freqBufID,
                                     "durBuf", durBufID,
                                     "interpBuf", interpBufID,
                                     "len", 1) --"amp", evt.amp
                    
                    --outputBundle:add("/sc/sc_timetag", ts)
                    
                    -- Visual feedback (immediate)
                    outputBundle:add("/mask/color", 0, 1, 1, evt.amp + 0.2)
                    print("Triggered note: " .. evt.note .. " with amp: " .. evt.amp .. " id " .. id)
                end
            end
        else
            -- Reset last_idx if we are outside of any event (e.g. gaps in sequence)
            -- But sequencer usually returns "previous event" until next?
            -- Actually seq:update returns event if t resets.
            if t < 0.1 then -- Heuristic reset at start of loop
               cue.last_idx = -1
            end
             
            -- decay visual
            outputBundle:add("/mask/color", 0, 0, 1, 0.1)
        end
    end
end

return cue
