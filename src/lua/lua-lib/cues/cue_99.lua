local M = {}

function M.init(output, state, time)
    print("Cue 99 Init: Waiting for MIDI...")
end

function M.update(event, analysis, output, state, cue_time, piece_time, source)
    -- Unified Event Loop
    
    if source == "timer" then
         -- Sequencer Logic
         if (math.floor(piece_time * 10) % 10 == 0) then
             print(string.format("Timer Tick: Time=%.2f", piece_time))
         end
         
    elseif source == "midi" then
         -- MIDI Logic
         if event:exists("/midi") then
            local msg = event:get("/midi")
            if type(msg) == "table" then
                local b1, b2, b3 = msg[1], msg[2], msg[3]
                print(string.format("Unified MIDI: %d %d %d (t=%.2f)", b1, b2, b3, piece_time))
            else
                print(string.format("Unified MIDI (single): %s (t=%.2f)", tostring(msg), piece_time))
            end
         end
         
    elseif source == "frame" then
         -- Visual Logic
         -- print("Frame")
    end
end
-- on_midi removed

return M
