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
    -- With persistent ID, we don't strictly need to declare it as a local variable 
    -- if we fetch it every frame, but fetching once in update/init is more efficient.
    
    -- BUT, if we hot-reload, init is called again. 
    -- The beauty of sc:persistent is that we can just get it.
    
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
    
    -- In a real scenario, we might want to ensure the synth is running on init?
    -- For now, let's just use the ID in update.
end

--- update() is called every frame.
function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    local dur = pieceTime - prevTime
    running_avg = running_avg + dur
    running_avg = running_avg / 2
    prevTime = pieceTime
    
    if source == "midi" then
        print("MIDI Event Received!")
        if event:exists("/midi") then
             local midi_msg = event:get("/midi")
             -- Hybrid return: >1 args returns a table
             if type(midi_msg) == "table" then
                 print("MIDI Message: " .. tostring(midi_msg[1]) .. ", " .. tostring(midi_msg[2]) .. ", " .. tostring(midi_msg[3]))
             else
                print("MIDI Message (single?): " .. tostring(midi_msg))
             end 
        end
    end

    if source == "frame" then

        frame_ticks = frame_ticks + 1
        -------------------------------------------------------------
        -- 1. Persistent Synth (Background Drone)
        -------------------------------------------------------------
        -- Gets a stable ID (e.g., 2005)
        -- 'is_new' is true if the ID was just created (or re-created after death).
        local synth_id, is_new = sc:persistentID("cue2_drone")

        -- Ensure it's running
        if is_new then
             -- Spawn infinite node. "default" is standard sine test synth.
            -- outputBundle:add("/sc/s_new", "default", synth_id, 0, 1, "freq", 440, "amp", 0.1)
             print("Spawned Persistent Synth: " .. synth_id)
        end

        -------------------------------------------------------------
        -- 2. Update Persistent Synth
        -------------------------------------------------------------
        local sine_wave = (math.sin(cueTime * ((2 * math.pi) / 10.0)) + 1) / 2
        local new_freq = sine_wave * 200 + 100 -- 100-300 Hz
        -- outputBundle:add("/sc/n_set", synth_id, "freq", new_freq)
        
        -- Visual feedback
        outputBundle:add("/filter/cutoff", new_freq * 10) 

        --print(cueTime)
             -- 3. One-Shot Grains (Buffer Pool Demo)
        -------------------------------------------------------------
        -- Only spawn a grain every 0.2 seconds (approx)
        if (frame_ticks % 30) == 0 then 
             -- Spawn ephemeral grain (auto-registers with C++ via nextID duration)
             local durs = {0.5, 0.1, 0.2, 0.5}
            local sum = 0
            for _, dur in ipairs(durs) do
                sum = sum + dur
            end
             local envSynthID = sc:nextID("envSynthID", sum * 1000)
             
             -- Allocate a dynamic buffer specifically linked to this grain.
             -- When the grain dies (after 500ms), this buffer ID is auto-freed.
             local freqBufID = sc:allocBuffer(envSynthID)
             local durBufID = sc:allocBuffer(envSynthID)
             local interpBufID = sc:allocBuffer(envSynthID)

             if freqBufID > 0 and durBufID > 0 and interpBufID > 0 then
                
                 -- 1. Fill buffers
                outputBundle:add("/sc/01/b_setn", freqBufID, 0, 4,     {400, 220, 330, 550} ) 
                outputBundle:add("/sc/02/b_setn", durBufID, 0, 4,      durs                 ) 
                outputBundle:add("/sc/03/b_setn", interpBufID, 0, 4,   {0.0, 0.5, 0.1, 0.0} ) 

                 -- 2. Spawn grain
                 outputBundle:add("/sc/04/s_new", "envSynth", envSynthID, 0, 1, "valBuf", freqBufID,"durBuf", durBufID, "interpBuf", interpBufID, "len", 4)

                -- print("Spawned grain with ID: " .. envSynthID .. " buffer ids " .. freqBufID .. " " .. durBufID .. " " .. interpBufID)
             else
                 print("Warning: Buffer pool exhausted!")
             end
        end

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
