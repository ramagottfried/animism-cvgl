local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")
package.loaded["sc_id_bus_defs"] = nil -- Force reload for dev
local id_bus_defs = require("sc_id_bus_defs")

---@type cvgl.Cue
local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "basic cue, only sending osc to max")
    -- You can perform one-time setup here if needed.
    outputBundle:add("/track/reset", 1)

        -- You can perform one-time setup here if needed.
    outputBundle:add("/sclang/getBuffers", 1) -- dont' need this since it is stored in C++, and will be updated when scsynth boots, but sometimes it gets lost in the mix
    outputBundle:print()

end

local count = 0

local prevPh = 0


--- update() is called every frame.
-- It now receives a 'draw_bundle' to populate directly.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
        
    if source == "timer" then
        
        local pc = prevPh
        local trigger = 0
        local nextPh = cueTime % 1.0
        if nextPh < pc then
            trigger = 1
        end
        prevPh = nextPh
        if trigger == 1 then
            sc_lib.spawn(outputBundle, {
                def = "bufPlayer",
                args = {
                    bufNum = sc:getSampleBufferIdByName("crashcym"),
                    auxAmpBuf = id_bus_defs.mix({ main=1.0, reverb=0.5 })
                }
            }) 

            sc_lib.spawn(outputBundle, {
                def = "sineSlider",
                args = {
                    dur = 0.3,

                    freqTimeBuf = {0.0, 0.5},
                    freqValBuf = {12500, 100},
                    freqSlideBuf = {1.0, 0.0},

                    ampTimeBuf = {0.0, 0.5, 1.0},
                    ampValBuf = {0.7, 0.5, 0.0},
                    ampSlideBuf = {0.0, 1.0, 0.0},
                    ampOffset = 0,
                    ampScale = 1,
                    
                    auxAmpBuf = id_bus_defs.mix({ main=0.0, reverb=0.4 })
                }
            }) 
            --outputBundle:print()
        end
    end
             
    
    local debug = false
    if nil and source == "frame" then

        local noteOn = analysis:noteOn_idx()
        if #noteOn > 0 then
            for _, idx in ipairs(noteOn) do
                local id = analysis:id(idx)
                local node_id, is_new = sc_lib.spawn_persistent(outputBundle, {
                    key = "sine_" .. id,
                    def = "sineSlider",
                    args = {
                        loop = 1,
                        fScale = 0.0,
                        aScale = 0.0,

                        fOffset = lib.scale(analysis:centroid_y(idx), 0, 1, 100, 1000),
                        aOffset = lib.scale(analysis:centroid_x(idx), 0, 1, 0, 0.3),
                                            
                        auxAmpBuf = id_bus_defs.mix({ main=0.5, reverb=1 })
                    }
                })
                printc("blue", "note on id " .. tostring(node_id) .. " new " .. tostring(is_new))
                --outputBundle:print()
                --debug = true
            end
                        
        end

        local sustain = analysis:sustain_idx()
        if #sustain > 0 then
            for _, idx in ipairs(sustain) do
                local id = analysis:id(idx)
                sc_lib.set_persistent(outputBundle, {
                    key = "sine_" .. id,
                    args = {
                        fOffset = lib.scale(analysis:centroid_y(idx), 0, 1, 100, 1000),
                        aOffset = lib.scale(analysis:centroid_x(idx), 0, 1, 0, 0.3),
                    }
                })
                --printc("green", "note sustain id " .. tostring(id))
            end
        end

        -- noteOff_prev_idx contains indices from the PREVIOUS frame
        -- We need to get the actual IDs from prev_id
        local noteOff = analysis:noteOff_prev_idx()
        local prev_id = analysis:prev_id()
        if #noteOff > 0 then
            for _, prev_idx in ipairs(noteOff) do
                local id = prev_id[prev_idx] -- Already 1-indexed by FFI
                if id then
                    printc("red", "note off id " .. id )
                    sc_lib.kill(outputBundle, "sine_" .. id)
                end
            end
            
        end


        --[[
        if count % 60 == 0 then -- Wait 2s for pool alloc to settle
             
             sc_lib.spawn(outputBundle, {
                def = "sineSlider",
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
                def = "sineSlider",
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

    if debug then
        print("[sc-1.lua] Dumping bundle content:")
        outputBundle:print()
    end
    count = count + 1
    
    
    
end

return cue
