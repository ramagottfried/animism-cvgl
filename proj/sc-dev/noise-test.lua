-- input-test.lua
-- Scratch cue for the "key" / "mouse" event sources and the mouseX()/mouseY()
-- poll. No SC involvement -- it only prints, so it is safe to leave loaded.
--
-- Try any key except the reserved ones (1-9, =, -, r for cue nav; and the
-- cmd chords cmd+c/a/f/w/esc) -- those are eaten before a cue sees them, and
-- the reserved list is printed once at boot.

local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")
package.loaded["sc_id_bus_defs"] = nil -- Force reload for dev
local id_bus_defs = require("sc_id_bus_defs")

---@type cvgl.Cue
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "mouse to noise test")
end

local lastPoll = 0
local lastTimerPoll = 0

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)

    if source == "timer" then
        if cueTime - lastTimerPoll >= 0.01 then
            lastTimerPoll = cueTime
            local mx, my = mouseX(), mouseY()
            
        end
    elseif source == "key" and event:get("/key/state", 0) == 1 then
            local key = event:get("/key/name", "?")
            if key == "x" then 
                -- ok this is fine, 
                -- but toggling over to the gl window to press the button is annoying
                -- better to use a midi controller for this or automate the call with a timer
                -- for testing.
                local noise_event = {
                    def = "noiseSynth",
                    args = {
                        dur = 1,
                        ampEnv = sc_lib.env({
                            x = {0.0, 1.0},
                            y = {1.0, 0.0}
                        }),
                        henon_freq_mode = 1, henonFreq_offset = 0, henonFreq_scale = 1,
                        henonFreqEnv = sc_lib.env({
                            x = {0.0, 0.1, 0.5},
                            y = {200.0, 30.0, 127.0}
                        }),
                        lpFreqEnv = sc_lib.env({
                            x = {0.0, 1.0},
                            y = {127.0, 50.0}
                        }),
                        lpFreq_scale = 1, lpFreq_offset = 0,

                        downSamp_offset = 10000, downSamp_scale = 0,

                        outAmpBuf = id_bus_defs.mix({ encoded = 1.0, reverb=0.2 })
                    }
                }
                sc_lib.spawn(outputBundle, noise_event) 
                sc_lib.describe(noise_event)
            end

    end
end

return cue
