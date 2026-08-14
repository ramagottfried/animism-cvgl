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
                        sc_lib.phrase{
                            dur = 1,
                            params = {
                                amp = sc_lib.param{ x = {0.0, 1.0}, y = {1.0, 0.0} },
                                henonFreq = sc_lib.param{ x = {0.0, 0.1, 0.5}, y = {200.0, 30.0, 127.0} },
                                lpFreq = sc_lib.param{ x = {0.0, 1.0}, y = {127.0, 50.0} },
                                downSamp = sc_lib.param(10000),
                            }
                        },
                        henon_freq_mode = 1,

                        outAmpBuf = id_bus_defs.mix({ encoded = 1.0, reverb=0.2 })
                    }
                }
                sc_lib.spawn(outputBundle, noise_event)
                sc_lib.describe(noise_event)
            end

    end
end

return cue
