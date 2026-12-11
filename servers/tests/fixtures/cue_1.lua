local status, lib = pcall(require, "lib.utils")
if not status then
    print("Error loading lib.utils: " .. tostring(lib))
    lib = nil
end

local cue = {}

local timer_ticks = 0
local frame_ticks = 0
local prevTime = 0

local running_avg = 0

--- init() is called once when the cue is first loaded.
function cue.init(outputBundle, stateBundle, pieceTime)
    -- This cue has no special one-time setup.
    prevTime = pieceTime
    print("Test Fixture Cue 1 Initialized.")
    outputBundle:set({
        ["/cv/use/preprocess"] = "basic",
        ["/cv/basic/gauss/sigma"] = 5,
        ["/threshold"] = 100,
        ["/gl/layer/1/enable"] = 1,
        ["/gl/layer/1/color"] = {1, 0, 1, 0.3},
        ["/gl/layer/1/invert"] = 1,
        ["/gl/hull/enable"] = 1,
        ["/gl/minrect/enable"] = 1
    })
    outputBundle:add("/filter/resonance", 0.7)

end

--- update() is called every frame.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    local dur = pieceTime - prevTime
    prevTime = pieceTime

    if source == "midi" then
        if event:exists("/midi") then
             local midi_msg = event:get("/midi")
             -- Hybrid return: >1 args returns a table
             if type(midi_msg) == "table" then
                 local status = midi_msg[1]
                 local d1 = midi_msg[2]
                 local d2 = midi_msg[3]
                 print("MIDI Message: " .. tostring(status) .. ", " .. tostring(d1) .. ", " .. tostring(d2))
             else
                print("MIDI Message (single?): " .. tostring(midi_msg))
             end 
        end
    end

    if source == "frame" then
        -- Simple test logic
        local sine_wave = (math.sin(cueTime * ((2 * math.pi) / 10.0)) + 1) / 2
        outputBundle:add("/filter/cutoff", sine_wave * 5000 + 200)

        local num_contours = analysis:num_contours()
        if num_contours > 5 then
            outputBundle:add("/gl/hull/color", 1, 0, 0, 1) -- Red
        else
            outputBundle:add("/gl/hull/color", 0, 1, 0, 1) -- Green
        end
        
        -- Timetag test hook
        if event:exists("/timetag_test") then
            local future_tag = event:computeTimetag(1.5)
            outputBundle:setTimetag(future_tag)
        end
    end
end

return cue
