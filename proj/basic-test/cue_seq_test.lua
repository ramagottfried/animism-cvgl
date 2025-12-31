local Sequencer = require("lib.Sequencer")

local cue = {}

-- Define a sequence of events
-- Each event is a table of OSC messages to send
local my_seq = Sequencer:new({
    times = {
        [0.0] = { ["/hull/color"] = {1, 0, 0, 1}, ["/hull/width"] = 2.0 },     -- Red at start
        [1.0] = { ["/hull/color"] = {0, 1, 0, 1}, ["/hull/width"] = 5.0 },     -- Green at 1s, thicker
        [2.0] = { ["/hull/color"] = {0, 0, 1, 1}, ["/hull/width"] = 2.0 },     -- Blue at 2s, thinner
        [3.0] = { ["/contour/enable"] = false },                               -- Disable contour
        [4.0] = { ["/contour/enable"] = true, ["/contour/color"] = {1, 1, 0, 1} }, -- Enable contour (Yellow)
    }
})

function cue.init(outputBundle, stateBundle, pieceTime)
    print("Sequencer Test Cue Initialized")
    
    outputBundle:set({
        ["/lua_bezier/enable"] = 0,
        ["/use/preprocess"] = 0,
        ["/gauss/sigma"] = 5,  
        ["/threshold"] = 100,
        ["/mask/enable"] = 0,
        ["/hull/enable"] = 1,    
        ["/minrect/enable"] = 1  
    })
    -- Ensure efficient lookup state is reset if needed (though :new does this)
    my_seq:init()
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
    
    -- Only run the sequencer logic on the timer or frame tick (avoid redundant checks on every MIDI event)
    if source == "timer" or source == "frame" then
        
        -- Use the optimized update method
        -- It returns { idx=..., event=... } only if we are in a valid time range
        -- It handles state internally so we don't scan from 0 every time
        local result = my_seq:update(cueTime)
        
        if result then
            -- We have an event for this time segment!
            -- Check if it's a NEW event or just the same one holding state?
            -- The sequencer returns the current valid event for the time 't'.
            -- To fire triggers only ONCE, we need to track change.
            -- However, for *state* setting (like color), repeating it is fine/safe.
            -- If you strictly want triggers, compare result.idx with a stored last_idx.
            
            local event_data = result.event -- This might be the raw table or {val=..., phase=...} wrapper
            
            -- Unwrap fast/phase wrapper if present
            local actions = event_data
            if event_data.val then actions = event_data.val end
            
            -- Apply all keys in the event as OSC messages
            for addr, val in pairs(actions) do
                -- specific handling for simple values vs lists (colors)
                if type(val) == "table" then
                     -- unpack color {r,g,b,a}
                     output:add(addr, unpack(val))
                elseif type(val) ~= "function" and addr ~= "dur" then
                     output:add(addr, val)
                end
            end
            
            -- Debug print (throttle or print on index change)
            if result.idx ~= cue.last_seq_idx then
                print(string.format("[Seq] Time: %.2f | Idx: %d", cueTime, result.idx))
                cue.last_seq_idx = result.idx
            end
        end
    end
end

cue.last_seq_idx = -1

return cue
