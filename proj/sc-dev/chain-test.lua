-- Runtime synth chains, both shapes.
--
--   c   a SERIES chain: noiseSynth -> distortStage -> distortStage
--   v   a FAN-OUT:      noiseSynth -> two distortStages in parallel
--   b   kill whatever is playing, without waiting for it to end itself
--
-- What a chain buys over three separate spawns is that it is ONE thing: one
-- group holds every stage, private buses carry the signal between them, and
-- freeing the group frees the lot. Nothing here polls or schedules -- the chain
-- ends when a phraseDriver with the default doneAction (free the group) runs out its dur.

local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")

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

--- The source, in both examples, as a list of stages: its own clock (dur 2.0), one
-- phrase stage per curve, and noiseSynth with the phrases mapped on. noiseSynth writes
-- raw mono and nothing else, so with no render stage after it the chain is a true
-- series insert: you hear the distortion, not the dry source alongside it. Add a
-- render{} stage reading "src" and you get parallel dry/wet for free -- `chain` never
-- touches a level, because those belong to the cue.
-- The source's driver has doneAction none: every effect behind it outlives its 2.0 s,
-- and a driver that ran out first would free the group and cut them off.
local function noise_source(name)
    return {
        { name = "srcDrv", def = "phraseDriver", from = false,
          args = { dur = 2.0, doneAction = sc_lib.done.none } },
        { name = "srcAmpP", def = "phrase", from = "srcDrv",
          args = { val = sc_lib.param{ x = {0.0, 0.15, 1.0}, y = {0.0, 0.9, 0.0} } } },
        { name = "srcHenonP", def = "phrase", from = "srcDrv",
          args = { val = sc_lib.param{ x = {0.0, 0.5, 1.0}, y = {90.0, 40.0, 120.0} } } },
        { name = "srcLpP", def = "phrase", from = "srcDrv",
          args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {120.0, 60.0} } } },
        {
            name = name,
            def  = "noiseSynth",
            from = false,   -- the first audio stage: not chained off the phrase stages before it
            map  = { amp = "srcAmpP", henonFreq = "srcHenonP", lpFreq = "srcLpP" },
            args = {
                downSamp = 8000,
                henon_freq_mode = 1,
                doneAction = sc_lib.done.freeGroup,
            },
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
        -- `drv` (2.2 s) is the chain's clock and, being the longest, the one that
        -- ends it: d2 outlives the 2.0 s source and rings on. Every body carries
        -- done.freeGroup, so a released gate would end the chain too.
        local stages = { { name = "drv", def = "phraseDriver", from = false, args = { dur = 2.2 } } }
        for _, st in ipairs(noise_source("src")) do stages[#stages + 1] = st end
        local rest = {
                { name = "panP", def = "phrase", from = "drv", args = {
                    val = sc_lib.param{ x = {0.0, 1.0}, y = {-40.0, 40.0} },
                } },
                { name = "d1DriveP", def = "phrase", from = "srcDrv", args = {
                    val = sc_lib.param{ x = {0.0, 1.0}, y = {1.0, 40.0} },
                } },
                {
                    name = "d1",
                    def  = "distortStage",
                    from = "src",
                    map  = { drive = "d1DriveP" },
                    args = {
                        lpFreq = 110,
                        amp    = 1.0,
                        doneAction = sc_lib.done.freeGroup,
                    },
                },
                { name = "d2LpP", def = "phrase", from = "drv", args = {
                    val = sc_lib.param{ x = {0.0, 1.0}, y = {130.0, 45.0} },
                } },
                { name = "d2AmpP", def = "phrase", from = "drv", args = {
                    val = sc_lib.param{ x = {0.0, 0.8, 1.0}, y = {1.0, 0.8, 0.0} },
                } },
                {
                    name = "d2",
                    def  = "distortStage",
                    from = "d1",
                    map  = { lpFreq = "d2LpP", amp = "d2AmpP" },
                    args = {
                        drive = 3.0,
                        doneAction = sc_lib.done.freeGroup,
                    },
                },
                -- The old pan curve (-40 -> 40) is a phrase stage mapped onto the
                -- render's pos/pos2 (distortStage is stereo, both at the same spot).
                -- Only d2 is heard; d1 is a middle stage and gets no render.
                sc_lib.render{ def = "renderHoa3x2", to = "ambi", from = "d2",
                               map = { pos = "panP", pos2 = "panP" } },
                sc_lib.send{ def = "sendFx2", from = "d2", levels = { reverb = 0.25 } },
        }
        for _, st in ipairs(rest) do stages[#stages + 1] = st end
        local group = sc_lib.chain(outputBundle, { group = "source", stages = stages })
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
        -- One driver, `drv`, clocks both leaves, so they are matched by construction
        -- and it ends the chain when their 2.4 s runs out.
        -- Each branch is its own dry render + send, so its level is folded: the
        -- dry gain multiplies the phrase amp, and the send is divided by it to
        -- keep the wet level at 0.2.
        local function branch(name, deg, tone, level)
            return {
                { name = name .. "DriveP", def = "phrase", from = "drv", args = {
                    val = sc_lib.param{ x = {0.0, 1.0}, y = {2.0, 25.0} },
                } },
                { name = name .. "AmpP", def = "phrase", from = "drv", args = {
                    val = sc_lib.param{ x = {0.0, 0.1, 1.0}, y = {0.0, level, 0.0} },
                } },
                {
                    name = name,
                    def  = "distortStage",
                    from = "src",
                    map  = { drive = name .. "DriveP", amp = name .. "AmpP" },
                    args = {
                        lpFreq = tone,
                        doneAction = sc_lib.done.freeGroup,
                    },
                },
                sc_lib.render{ def = "renderHoa3x2", to = "ambi", from = name, pos = { deg, deg } },
                sc_lib.send{ def = "sendFx2", from = name, levels = { reverb = 0.2 / level } },
            }
        end

        local stages = { { name = "drv", def = "phraseDriver", from = false, args = { dur = 2.4 } } }
        for _, st in ipairs(noise_source("src")) do stages[#stages + 1] = st end
        for _, b in ipairs({ branch("b1", -60, 100, 0.9),
                             branch("b2",  60, 135, 0.7) }) do
            for _, st in ipairs(b) do stages[#stages + 1] = st end
        end

        local group, ids = sc_lib.chain(outputBundle, {
            group  = "source",
            stages = stages,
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
