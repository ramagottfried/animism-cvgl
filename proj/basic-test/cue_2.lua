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
    print("Minimal Test Cue Initialized 2.")
    outputBundle:set({
        ["/use/preprocess"] = 0,
        ["/gauss/sigma"] = 5,  -- smaller blur to preserve edges
        ["/threshold"] = 100,
        ["/mask/enable"] = 1,
        ["/mask/color"] = {1, 0, 1, 0.3},
        ["/mask/invert"] = 1,
        ["/hull/enable"] = 1,    -- Explicitly re-enable in case previous cue disabled it
        ["/minrect/enable"] = 1  -- Explicitly re-enable
    })

end

--- update() is called every frame.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    local dur = pieceTime - prevTime
    running_avg = running_avg + dur
    running_avg = running_avg / 2

    --print("time: " .. cueTime .. " piece time: " .. pieceTime .. " source: " .. source .. " update time: " .. dur .. " running avg: " .. running_avg)
    prevTime = pieceTime

    
    if source == "midi" then
        print("MIDI Event Received!")
        if event:exists("/midi") then
             -- We need to see how to access the arguments.
             -- Assuming bound 'get' returns the first arg, or we can use a loop if available?
             -- The MapOSC wrapper might have 'getArgs' or similar?
             -- Inspecting MapOSC_FFI might be needed if this fails, but let's try basic print first.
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
        -- OSC logic for audio server (can be commented out if not needed for testing)
        local sine_wave = (math.sin(cueTime * ((2 * math.pi) / 10.0)) + 1) / 2
        outputBundle:add("/filter/cutoff", sine_wave * 5000 + 200)


        local num_contours = analysis:get_num_contours()

        -- --- Declarative control of C++ managed 'auto_hull' ---
        -- This simply changes the color of the hull based on the number of contours.
        if num_contours > 5 then
            outputBundle:add("/hull/color", 1, 0, 0, 1) -- Red
        else
            outputBundle:add("/hull/color", 0, 1, 0, 1) -- Green
        end

        -- --- Declarative control for the C++ managed filled contour ---
        -- This enables or disables the filled contour based on presence.
        outputBundle:add("/contour/enable", 0)
        outputBundle:add("/contour/color", 0, 1, 1, 0.1)


        -- All dynamic, per-contour drawing loops have been removed for this test.
    end
end

return cue
