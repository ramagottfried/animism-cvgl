local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")

---@type cvgl.Cue
local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "test cue, triggered on object movement")
    -- You can perform one-time setup here if needed.
    --outputBundle:add("/sclang/getBuffers", 1) -- dont' need this since it is stored in C++, and will be updated when scsynth boots, but sometimes it gets lost in the mix
    --outputBundle:print()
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

            sc_lib.chain(outputBundle, { stages = {
                { name = "src", def = "bufPlayer", to = { "rend", "wet" }, args = {
                    bufNum = sc:getSampleBufferIdByName("rimshot"),
                    doneAction = sc_lib.done.freeGroup,
                } },
                { name = "rend", def = "renderHoa3", to = "ambi", args = { pos = 0 } },
                { name = "wet", def = "sendDup2", to = "reverbSend", args = { amp = 0.5 } },
            } })
--[[
            sc_lib.chain(outputBundle, { stages = {
                { name = "drv", def = "phraseDriver", to = { "freqP", "ampP" }, args = { dur = 0.1 } },
                { name = "freqP", def = "phrase", to = "src.freq", args = { val = sc_lib.param{ x = {0.0, 0.05}, y = {12500, 100} } } },
                { name = "ampP", def = "phrase", to = "src.amp", args = { val = sc_lib.param{ x = {0.0, 0.1, 1.0}, y = {0.0, 1.0, 0.0} } } },
                { name = "src", def = "sineSlider", to = "wet",
                  args = { doneAction = sc_lib.done.freeGroup } },
                { name = "wet", def = "send2", to = "reverbSend", args = { amp = 1 } },
            } })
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
                -- granubuf reads its per-grain order-3 gains from the pan stage (pan.to = "src"), so it
                -- writes straight to ambi (`to`). No send fits a 16-channel source, so
                -- the old reverb send is dropped (see the sustain block).
                local node_id = sc_lib.chain(outputBundle, { key = "granu_" .. id, stages = {
                    { name = "pan", def = "renderHoa3", to = "src", args = { pos = 0, gainsMode = 1 } },
                    { name = "src", def = "granubuf", to = "ambi", args = {
                        -- no driver: the plain controls never end, so the node lives until killed
                        -- (loop = 1 was what kept the old in-def phrase from auto-killing it).
                        -- <name>Lag smooths the per-frame sets below.
                        trigRate = 1,
                        trigRateLag = 0.1, rateLag = 0.1, ampLag = 0.01,
                        amp = lib.scale_clip(analysis:contour_area(idx), 0, 0.25, 0., 1.0),
                        buf = sc:getSampleBufferIdByIndex(lib.scale(analysis:contour_area(idx), 0, 0.5, 0., sampleCount) % sampleCount), -- Provide the buffer ID
                        rate = lib.scale(analysis:contour_area(idx), 0, 0.025, 0.5, 2.0),
                    } },
                } })
                local is_new = node_id ~= nil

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
                        trigRate = lib.scale_clip(analysis:elapsed_contour(idx), 0, 1, 0.02, 0.000001),
                        amp = lib.scale_clip(analysis:elapsed_contour(idx), 0, 1, 1, 0.0) * lib.scale_clip(analysis:contour_area(idx), 0, 0.025, 0., 1.0),
                        rate = lib.scale(analysis:contour_area(idx), 0, 0.25, 10, 1.0),
                        -- (old reverb send ramp dropped: no send stage fits granubuf's 16 channels)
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

             sc_lib.chain(outputBundle, { stages = {
                 { name = "drv", def = "phraseDriver", to = { "freqP", "ampP" }, args = { dur = 0.1 } },
                 { name = "freqP", def = "phrase", to = "src.freq", args = { val = sc_lib.param{ x = {0.0, 0.05}, y = {12500, 100} } } },
                 { name = "ampP", def = "phrase", to = "src.amp", args = { val = sc_lib.param{ x = {0.0, 0.1, 1.0}, y = {0.0, 1.0, 0.0} } } },
                 { name = "src", def = "sineSlider", to = { "0->rendL", "1->rendR", "wet" },
                   args = { doneAction = sc_lib.done.freeGroup } },
                 { name = "rendL", def = "renderHoa3", to = "ambi", args = { pos = -22.5 } },
                 { name = "rendR", def = "renderHoa3", to = "ambi", args = { pos = 22.5 } },
                 { name = "wet", def = "send2", to = "reverbSend", args = { amp = 1 } },
             } })

            sc_lib.chain(outputBundle, { stages = {
                { name = "drv", def = "phraseDriver", to = { "freqP", "ampP" }, args = { dur = 0.5 } },
                { name = "freqP", def = "phrase", to = "src.freq", args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {math.random(100, 1000), math.random(100, 1000)} } } },
                { name = "ampP", def = "phrase", to = "src.amp", args = { val = sc_lib.param{ x = {0.0, 0.01, 1.0}, y = {0.0, 1.0, 0.0}, scale = 0.2 } } },
                { name = "src", def = "sineSlider", to = "wet",
                  args = { doneAction = sc_lib.done.freeGroup } },
                { name = "wet", def = "send2", to = "reverbSend", args = { amp = 1.0 } },
            } })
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
