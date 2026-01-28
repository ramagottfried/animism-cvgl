local sc_lib = require("lib.sc")
local id_bus_defs = require("sc_id_bus_defs")

local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "basic cue, only sending osc to max")
    -- You can perform one-time setup here if needed.
end

local count = 0

--- update() is called every frame.
-- It now receives a 'draw_bundle' to populate directly.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    
    if source == "frame" then
        
        if count % 60 == 0 then -- Wait 2s for pool alloc to settle
             
             sc_lib.spawn(outputBundle, {
                name = "phasorSynth",
                args = {
                    freqTimeBuf = {0.0, 0.2},
                    freqValBuf = {400, 1500},
                    freqSlideBuf = {1.0, 0.0},
                    
                    ampTimeBuf = {0.0, 0.2},
                    ampValBuf = {0.0, 1.0},
                    ampSlideBuf = {1.0, 0.0},
                    
                    fScale = 1,
                    fOffset = 0,
                    aScale = 0.5,
                    aOffset = 0,
                    
                    dur = 0.1,
                                        
                    -- Routing: Direct Main Out + Aux Sends
                    -- Aux Levels (Mapped to Global: Main, Reverb, Aux2, Aux3, Aux4)
                    auxAmpBuf = id_bus_defs.mix({ main=1.0, reverb=0.5 })
                }
            })
        end
        if count % 30 == 0 then -- Wait 2s for pool alloc to settle
             
             sc_lib.spawn(outputBundle, {
                name = "phasorSynth",
                args = {
                    fOffset = 1000,
                    aOffset = 0.5,
                    dur = 0.01,
                                        
                    -- Reverb Heavy (Main=0, Verb=1.0)
                    auxAmpBuf = id_bus_defs.mix({ main=0.0, reverb=1.0 })
                }
            })
        end
        count = count + 1
    end

end

return cue
