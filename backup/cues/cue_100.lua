local M = {}

local timer_ticks = 0
local frame_ticks = 0
local start_time = 0

function M.init(output, state, time)
    start_time = time
    print("STRESS TEST BEGIN: 1000Hz Timer Target")
end

function M.update(event, analysis, output, state, cue_time, piece_time, source)
    
    -- Heavy Math Loop (simulate work)
    local x = 0
    for i=1,1000 do
        x = x + math.sin(i * piece_time) + math.cos(i * cue_time)
    end

    if source == "timer" then
        timer_ticks = timer_ticks + 1
        
        -- High frequency OSC output generation (simulate sequencer traffic)
        output:add("/stress/timer", timer_ticks, x)
        
        if timer_ticks % 1000 == 0 then
            local elapsed = piece_time
            local rate = timer_ticks / (elapsed > 0 and elapsed or 1)
            print(string.format("[TIMER] Ticks: %d | Approx Rate: %.2f Hz | Load Val: %.2f", timer_ticks, rate, x))
        end
        
    elseif source == "frame" then
        frame_ticks = frame_ticks + 1
        
        -- Generate visual load (lines)
        output:add("/stress/frame", frame_ticks)
        
        if frame_ticks % 60 == 0 then
            print(string.format("[FRAME] Ticks: %d | Time: %.2f", frame_ticks, piece_time))
        end
    end
end

return M
