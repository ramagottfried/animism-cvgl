-- Runtime synth chains, both shapes.
--
--   c   a SERIES chain: noiseSynth -> distortStage -> distortStage
--   v   a FAN-OUT:      noiseSynth -> two distortStages in parallel
--   b   kill whatever is playing, without waiting for it to end itself
--
-- What a chain buys over three separate spawns is that it is ONE thing: one
-- group holds every stage, private buses carry the signal between them, and
-- freeing the group frees the lot. Nothing here polls or schedules -- the chain
-- ends when the stage carrying `sc_lib.done.freeGroup` finishes its phrase.

local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")
package.loaded["sc_id_bus_defs"] = nil -- Force reload for dev
local id_bus_defs = require("sc_id_bus_defs")

---@type cvgl.Cue
local cue = {}

-- The group ID of the chain currently playing, so `b` can free it. One at a
-- time here for clarity; nothing stops several chains running at once, each
-- holding its own buses until it ends.
local playing = nil

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "chain test -- c: series, v: fan-out, b: kill")
    playing = nil
end

--- The source, in both examples. Its OWN renderings are zeroed
-- (`outAmpBuf = mix{}`) so the chain is a true series insert: you hear the
-- distortion, not the dry source alongside it. Give `encoded` a level here
-- instead and you get parallel dry/wet for free -- `chain` never touches a
-- level, because those belong to the cue.
local function noise_source(name)
    return {
        name = name,
        def  = "noiseSynth",
        args = {
            sc_lib.phrase{
                dur = 2.0,
                params = {
                    amp       = sc_lib.param{ x = {0.0, 0.15, 1.0}, y = {0.0, 0.9, 0.0} },
                    henonFreq = sc_lib.param{ x = {0.0, 0.5, 1.0},  y = {90.0, 40.0, 120.0} },
                    lpFreq    = sc_lib.param{ x = {0.0, 1.0},       y = {120.0, 60.0} },
                    downSamp  = sc_lib.param(8000),
                },
            },
            henon_freq_mode = 1,
            outAmpBuf = id_bus_defs.mix{},
        },
    }
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source ~= "key" or event:get("/key/state", 0) ~= 1 then return end
    local key = event:get("/key/name", "?")

    if key == "c" then
        -- SERIES. Each stage reads the one before it, which is what a bare
        -- list means -- no `from` needed. Two buses: source->grit, grit->body.
        --
        -- Only the LAST stage carries done.freeGroup. Every distortStage
        -- defaults to done.freeSelf, so without that the chain would end at
        -- whichever stage finished first, and a shorter middle phrase would cut
        -- the tail off the longer one behind it.
        local group = sc_lib.chain(outputBundle, {
            group  = "source",
            stages = {
                noise_source("src"),
                {
                    def  = "distortStage",
                    args = {
                        sc_lib.phrase{
                            dur = 2.0,
                            params = {
                                drive  = sc_lib.param{ x = {0.0, 1.0}, y = {1.0, 40.0} },
                                lpFreq = sc_lib.param(110),
                                amp    = sc_lib.param(1.0),
                                -- pinned, not left unset: this stage is not
                                -- rendered, and pan_scale is 1, so an unsent
                                -- pan would read the null buffer instead.
                                pan    = sc_lib.param(0),
                            },
                        },
                        outAmpBuf = id_bus_defs.mix{},   -- a middle stage is not heard
                    },
                },
                {
                    def  = "distortStage",
                    args = {
                        sc_lib.phrase{
                            dur = 2.2,                   -- outlives the source, so it rings on
                            params = {
                                drive  = sc_lib.param(3.0),
                                lpFreq = sc_lib.param{ x = {0.0, 1.0}, y = {130.0, 45.0} },
                                amp    = sc_lib.param{ x = {0.0, 0.8, 1.0}, y = {1.0, 0.8, 0.0} },
                                pan    = sc_lib.param{ x = {0.0, 1.0}, y = {-40.0, 40.0} },
                            },
                        },
                        doneAction = sc_lib.done.freeGroup,
                        outAmpBuf  = id_bus_defs.mix{ chainOut = 1.0, reverb = 0.25 },
                    },
                },
            },
        })
        printc("yellow", "attempting to chain: group " .. group)

        if group then
            playing = group
            printc("blue", "series chain: group " .. group)
        end

    elseif key == "v" then
        -- FAN-OUT. Both effects name the same source with `from`, so they read
        -- ONE bus -- In.ar does not consume it, and a second bus would only
        -- carry an identical copy. The two share the `chainOut` gain slot but
        -- have their own outAmpBuf buffers, so their levels and pans differ.
        --
        -- Matched `dur` on the two leaves, deliberately: whichever carries
        -- done.freeGroup ends the chain, so a shorter one would cut the other
        -- off mid-phrase. Only one leaf gets it; make the other shorter if that
        -- is what you want.
        local function branch(deg, tone, level, ends_chain)
            return {
                def  = "distortStage",
                from = "src",
                args = {
                    sc_lib.phrase{
                        dur = 2.4,
                        params = {
                            drive  = sc_lib.param{ x = {0.0, 1.0}, y = {2.0, 25.0} },
                            lpFreq = sc_lib.param(tone),
                            amp    = sc_lib.param{ x = {0.0, 0.1, 1.0}, y = {0.0, 1.0, 0.0} },
                            pan    = sc_lib.param(deg),
                        },
                    },
                    doneAction = ends_chain and sc_lib.done.freeGroup or nil,
                    outAmpBuf  = id_bus_defs.mix{ chainOut = level, reverb = 0.2 },
                },
            }
        end

        local group, ids = sc_lib.chain(outputBundle, {
            group  = "source",
            stages = {
                noise_source("src"),
                branch(-60, 100, 0.9, false),
                branch( 60, 135, 0.7, true),   -- this one ends the chain
            },
        })
        if group then
            playing = group
            printc("blue", "fan-out chain: group " .. group
                .. ", source node " .. tostring(ids.src))
        end

    elseif key == "b" then
        -- Freeing a GROUP frees every node inside it, so one message stops a
        -- whole chain however many stages it had. The chain buses come back
        -- through the /n_end that follows.
        if playing then
            sc_lib.kill(outputBundle, playing)
            printc("blue", "killed group " .. playing)
            playing = nil
        end
    end
end

return cue
