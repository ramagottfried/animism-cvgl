local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")

local seq = require("Sequencer")

---@type cvgl.Cue
local cue = {}

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "test cue, looping sequence")
    -- You can perform one-time setup here if needed.
    --outputBundle:add("/track/reset", 1)

    --outputBundle:print()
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
            -- bufPlayer is raw mono: dry render to ambi plus a B-format reverb send
            sc_lib.chain(outputBundle, { stages = {
                { name = "src", def = "bufPlayer", to = { "rend", "enc1" }, args = {
                    bufNum = sc:getSampleBufferIdByName("crashcym"),
                    doneAction = sc_lib.done.freeGroup,
                } },
                { name = "rend", def = "renderHoa3", to = "ambi", args = { pos = 0 } },
                { def = "renderHoa1", name = "enc1", to = "wet", args = { pos = 0 } },
                { name = "wet", def = "send4", to = "bRev", args = { amp = 0.5 } },
            } })

            -- sineSlider is stereo (its old width 45 is the pos spread); wet only, so no ambi render.
            -- The driver's dur ends the voice and frees the whole group.
            sc_lib.chain(outputBundle, { stages = {
                { name = "drv", def = "phraseDriver", to = { "freqP", "ampP" }, args = { dur = 0.3 } },
                { name = "freqP", def = "phrase", to = "src.freq",
                  args = { val = sc_lib.param{ x = {0.0, 0.5}, y = {12500, 500} } } },
                { name = "ampP", def = "phrase", to = "src.amp",
                  args = { val = sc_lib.param{ x = {0.0, 0.5, 1.0}, y = {0.7, 0.5, 0.0} } } },
                { name = "src", def = "sineSlider", to = { "0->enc1L", "1->enc1R" },
                  args = { doneAction = sc_lib.done.freeGroup } },   -- a released gate frees its render/send stages too
                { def = "renderHoa1", name = "enc1L", to = "wet", args = { pos = -22.5 } },
                { def = "renderHoa1", name = "enc1R", to = "wet", args = { pos = 22.5 } },
                { name = "wet", def = "send4", to = "bRev", args = { amp = 0.4 } },
            } })
            --outputBundle:print()
        end
    end


    local debug = false
    if nil and source == "frame" then

        local noteOn = analysis:noteOn_idx()
        if #noteOn > 0 then
            for _, idx in ipairs(noteOn) do
                local id = analysis:id(idx)
                -- dry 0.5 folded into amp (x0.5 here and in the sustain set below); reverb 1 / 0.5 = 2
                local node_id = sc_lib.chain(outputBundle, { key = "sine_" .. id, stages = {
                    -- no driver: every control is plain, and the voice lives until killed.
                    -- freqLag/ampLag smooth the per-frame sets below.
                    { name = "src", def = "sineSlider", to = { "0->rendL", "1->rendR", "wet" }, args = {
                        freq = lib.scale(analysis:centroid_y(idx), 0, 1, 100, 1000),
                        amp  = 0.5 * lib.scale(analysis:centroid_x(idx), 0, 1, 0, 0.3),
                        freqLag = 0.1, ampLag = 0.01,
                        doneAction = sc_lib.done.freeGroup,
                    } },
                    { name = "rendL", def = "renderHoa3", to = "ambi", args = { pos = -22.5 } },
                    { name = "rendR", def = "renderHoa3", to = "ambi", args = { pos = 22.5 } },
                    { name = "wet", def = "send2", to = "reverbSend", args = { amp = 2 } },
                } })
                local is_new = node_id ~= nil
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
                        freq = lib.scale(analysis:centroid_y(idx), 0, 1, 100, 1000),
                        amp  = 0.5 * lib.scale(analysis:centroid_x(idx), 0, 1, 0, 0.3),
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
