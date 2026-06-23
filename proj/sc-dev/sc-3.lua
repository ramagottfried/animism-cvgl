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
    outputBundle:add("/sclang/getBuffers", 1) -- dont' need this since it is stored in C++, and will be updated when scsynth boots, but sometimes it gets lost in the mix
    outputBundle:print()
end

local count = 0

local prevPh = 0


--- update() is called every frame.
-- It now receives a 'draw_bundle' to populate directly.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
        
    if nil and source == "timer" then
        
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
                    bufNum = sc:getSampleBufferIdByName("rimshot"),                                    
                    auxAmpBuf = id_bus_defs.mix({ main=1.0, reverb=0.5 })
                }
            }) 
--[[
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
                                    
                    auxAmpBuf = id_bus_defs.mix({ main=0.0, reverb=1 })
                }
            }) 
--]]
        end
    end
             
    
    local debug = false
    if source == "frame" then

        local sampleCount = sc:getSampleBufferCount()
        local noteOn = analysis:noteOn_idx()
        if #noteOn > 0 then
            for _, idx in ipairs(noteOn) do
                local id = analysis:id(idx)
                local node_id, is_new = sc_lib.spawn_persistent(outputBundle, {
                    key = "granu_" .. id,
                    def = "granubuf",
                    args = {
                        loop = 1, -- required for persistent nodes to avoid auto-kill at end of envelope

                        trigRateOffset = 1,
                        ampOffset = lib.scale_clip(analysis:contour_area(idx), 0, 0.25, 0., 1.0),
                        bufOffset = sc:getSampleBufferIdByIndex(lib.scale(analysis:contour_area(idx), 0, 0.5, 0., sampleCount) % sampleCount), -- Provide the buffer ID
                        rateOffset = lib.scale(analysis:contour_area(idx), 0, 0.025, 0.5, 2.0),
                                            
                        auxAmpBuf = id_bus_defs.mix({ main=1, reverb=0.0 })
                    }
                })

                --print(analysis:contour_area(idx))
                --printc("blue", "note on id " .. tostring(node_id) .. " new " .. tostring(is_new))
                
                --debug = true
            end
           outputBundle:print()        
        end

        local sustain = analysis:sustain_idx()
        if #sustain > 0 then
            for _, idx in ipairs(sustain) do
                local id = analysis:id(idx)
                sc_lib.set_persistent(outputBundle, {
                    key = "granu_" .. id,
                    args = {
                        trigRateOffset = lib.scale_clip(analysis:elapsed_contour(idx), 0, 1, 0.02, 0.000001),
                        ampOffset = lib.scale_clip(analysis:elapsed_contour(idx), 0, 1, 1, 0.0) * lib.scale_clip(analysis:contour_area(idx), 0, 0.025, 0., 1.0),
                        rateOffset = lib.scale(analysis:contour_area(idx), 0, 0.25, 10, 1.0),
                        auxAmpBuf = id_bus_defs.mix({ main=1, reverb=lib.scale_clip(analysis:elapsed_contour(idx), 0, 5, 0, 0.012) })

                    }
                })
               -- printc("green", "elapsed_contour " .. tostring(analysis:elapsed_contour(idx)))
            end
           -- outputBundle:print()
        end


        -- noteOff_prev_idx contains indices from the PREVIOUS frame
        -- We need to get the actual IDs from prev_id
        local noteOff = analysis:noteOff_prev_idx()
        local prev_id = analysis:prev_id()
        if #noteOff > 0 then
            for _, prev_idx in ipairs(noteOff) do
                local id = prev_id[prev_idx] -- Already 1-indexed by FFI
                if id then
--                    printc("red", "note off id " .. id )
                    sc_lib.kill(outputBundle, "granu_" .. id)
                end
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

    if debug then
        print("[sc-1.lua] Dumping bundle content:")
        outputBundle:print()
    end
    count = count + 1
    
    
    
end

return cue
