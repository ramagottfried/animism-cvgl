local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")
local id_bus_defs = require("sc_id_bus_defs")

---@type cvgl.Cue
local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "basic cue, only sending osc to max")
    -- You can perform one-time setup here if needed.
end

local count = 0

local synths = {}

--- update() is called every frame.
-- It now receives a 'draw_bundle' to populate directly.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    
    if source == "frame" then

        local noteOn = analysis:noteOn_idx()
        if #noteOn > 0 then
            for _, value in ipairs(noteOn) do
                synths[value] = sc_lib.spawn(outputBundle, {
                    name = "sineSlider",
                    args = {
                        loop = 1,
                        fScale = 0.0,
                        aScale = 0.0,

                        fOffset = lib.scale(analysis:centroid_x(value), 0, 1, 100, 1000),
                        aOffset = lib.scale(analysis:centroid_y(value), 0, 1, 0, 1.0),
                                            
                        auxAmpBuf = id_bus_defs.mix({ main=0.5, reverb=1 })
                    }
                })
                printc("blue", "note on id " .. value .. " synth node " .. synths[value])
            end
                        
        end

        local sustain = analysis:sustain_idx()
        if #sustain > 0 then
            for _, value in ipairs(sustain) do
                sc_lib.set_persistent(outputBundle, {
                    node_id = synths[value],
                    args = {
                        fOffset = lib.scale(analysis:centroid_x(value), 0, 1, 100, 1000),
                        aOffset = lib.scale(analysis:centroid_y(value), 0, 1, 0, 1.0),
                    }
                })
                printc("green", "note sustain id " .. tostring(value) .. " synth node " .. tostring(synths[value]))
            end
        end

        local noteOff = analysis:noteOff_prev_idx()
        if #noteOff > 0 then
            for _, value in ipairs(noteOff) do
                printc("red", "note off id " .. value .. " synth node " .. synths[value])
                sc_lib.kill(outputBundle, synths[value])
                table.remove(synths, value)
            end
            
        end


        --[[
        if count % 60 == 0 then -- Wait 2s for pool alloc to settle
             
             sc_lib.spawn(outputBundle, {
                name = "sineSlider",
                args = {
                    dur = 0.1,

                    freqTimeBuf = {0.0, 0.05},
                    freqValBuf = {12500, 100},
                    freqSlideBuf = {1.0, 0.0},
                    
                    ampTimeBuf = {0.0, 0.1, 1.0},
                    ampValBuf = {0.0, 1.0, 0.0},
                    ampSlideBuf = {1.0, 1.0, 0.0},
                                        
                    auxAmpBuf = id_bus_defs.mix({ main=0.5, reverb=1 })
                }
            })

            sc_lib.spawn(outputBundle, {
                name = "sineSlider",
                args = {
                    dur = 0.5,

                    freqTimeBuf = {0.0, 1.0},
                    freqValBuf = {math.random(100, 1000), math.random(100, 1000)},
                    freqSlideBuf = {1.0, 0.0},
                    
                    ampTimeBuf = {0.0, 0.01, 1.0},
                    ampValBuf = {0.0, 1.0, 0.0},
                    ampSlideBuf = {1.0, 1.0, 0.0},
                                        
                    aScale = 0.2,
                    
                    auxAmpBuf = id_bus_defs.mix({ main=0.0, reverb=1.0 })
                }
            })
        end
        count = count + 1
        --]]


    end

end

return cue
