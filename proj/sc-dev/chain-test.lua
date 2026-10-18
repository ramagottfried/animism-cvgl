-- Runtime synth chains, both shapes.
--
--   c   a SERIES chain: noiseSynth -> distSaturate -> lpMoog -> distSaturate -> lpMoog
--   v   a FAN-OUT:      noiseSynth -> two distSaturate -> lpMoog branches in parallel
--   b   kill whatever is playing, without waiting for it to end itself
--
-- What a chain buys over three separate spawns is that it is ONE thing: one
-- group holds every stage, private buses carry the signal between them, and
-- freeing the group frees the lot. Nothing here polls or schedules -- the chain
-- ends when a phraseDriver with the default doneAction (free the group) runs out its dur.

local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")
-- d.<def>(args, { name, to }) builds the same { def = ..., args = ... } stage
-- table as a literal, with autocompletion for def names and args (the "wet"
-- stage below is written this way; the rest stay literals).
local d = require("lib.sc.defs")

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
-- phrase stage per curve, and noiseSynth with the phrases mapped on (each phrase's
-- `to = "<name>.<control>"`). `srcTo` is where the source's output goes; `drvTo` are
-- extra stages the source's driver also clocks. noiseSynth writes
-- raw mono and distSaturate reads stereo, so a sendDup2 stage ("<name>Up") copies
-- it onto both channels and is what actually writes to `srcTo`. Nothing else is
-- written, so with no render stage after it the chain is a true
-- series insert: you hear the distortion, not the dry source alongside it. Add a
-- render stage (`to = "ambi"`) that "src" writes to and you get parallel dry/wet for free -- `chain`
-- never touches a level, because those belong to the cue.
-- The source's driver has doneAction none: every effect behind it outlives its 2.0 s,
-- and a driver that ran out first would free the group and cut them off.
local function noise_source(name, srcTo, drvTo)
    local drvTargets = { "srcAmpP", "srcHenonP", "srcLpP" }
    for _, t in ipairs(drvTo) do drvTargets[#drvTargets + 1] = t end
    return {
        { name = "srcDrv", def = "phraseDriver", to = drvTargets,
          args = { dur = 2.0, doneAction = sc_lib.done.none } },
        { name = "srcAmpP", def = "phrase", to = name .. ".amp",
          args = { val = sc_lib.param{ x = {0.0, 0.15, 1.0}, y = {0.0, 0.9, 0.0} } } },
        -- the phrase is MIDI notes; henonFreq is Hz, so an mtof stage sits between
        { name = "srcHenonP", def = "phrase", to = name .. "Mtof",
          args = { val = sc_lib.param{ x = {0.0, 0.5, 1.0}, y = {90.0, 40.0, 120.0} } } },
        { name = name .. "Mtof", def = "mtof", to = name .. ".henonFreq" },
        { name = "srcLpP", def = "phrase", to = name .. ".lpFreq",
          args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {120.0, 60.0} } } },
        {
            name = name,
            def  = "noiseSynth",
            to   = name .. "Up",
            args = {
                downSamp = 8000,
            },
        },
        { name = name .. "Up", def = "sendDup2", to = srcTo, args = { amp = 1.0 } },
    }
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source ~= "key" or event:get("/key/state", 0) ~= 1 then return end
    local key = event:get("/key/name", "?")

    if key == "c" then
        -- SERIES. Each stage names the next as its `to`: src.to = "d1", d1.to = "d2".
        -- Two buses: source->grit, grit->body.
        --
        -- `drv` (2.2 s) is the chain's clock and, being the longest, the one that
        -- ends it: d2 outlives the 2.0 s source and rings on.
        local stages = { { name = "drv", def = "phraseDriver", to = { "panP", "d2LpP", "d2AmpP" }, args = { dur = 2.2 } } }
        for _, st in ipairs(noise_source("src", "d1", { "d1DriveP" })) do stages[#stages + 1] = st end
        local rest = {
                { name = "panP", def = "phrase", to = { "rendL.pos", "rendR.pos" }, args = {
                    val = sc_lib.param{ x = {0.0, 1.0}, y = {-40.0, 40.0} },
                } },
                { name = "d1DriveP", def = "phrase", to = "d1.drive", args = {
                    val = sc_lib.param{ x = {0.0, 1.0}, y = {1.0, 40.0} },
                } },
                {
                    name = "d1",
                    def  = "distSaturate",
                    to   = "d1Lp",
                    args = {
                        amp    = 1.0,
                    },
                },
                { name = "d1Lp", def = "lpMoog", to = "d2", args = { midi = 110 } },
                { name = "d2LpP", def = "phrase", to = "d2Lp.midi", args = {
                    val = sc_lib.param{ x = {0.0, 1.0}, y = {130.0, 45.0} },
                } },
                { name = "d2AmpP", def = "phrase", to = "d2.amp", args = {
                    val = sc_lib.param{ x = {0.0, 0.8, 1.0}, y = {1.0, 0.8, 0.0} },
                } },
                {
                    name = "d2",
                    def  = "distSaturate",
                    to   = "d2Lp",
                    args = {
                        drive = 3.0,
                    },
                },
                { name = "d2Lp", def = "lpMoog", to = { "0->rendL", "1->rendR", "wet" } },
                -- The old pan curve (-40 -> 40) is a phrase stage mapped onto the
                -- two renders' pos (rendL/rendR; the chain is stereo, one pan per channel).
                -- Only d2 is heard; d1 is a middle stage and gets no render.
                { name = "rendL", def = "renderHoa3", to = "ambi" },
                { name = "rendR", def = "renderHoa3", to = "ambi" },
                d.send2("wet", { amp = 0.25 }, { to = "reverbSend" }),
        }
        for _, st in ipairs(rest) do stages[#stages + 1] = st end
        local group = sc_lib.chain(outputBundle, { group = "source", stages = stages })
        printc("yellow", "attempting to chain: group " .. tostring(group))

        if group then
            playing = group
            printc("blue", "series chain: group " .. group)
        end

    elseif key == "v" then
        -- FAN-OUT. The source's `to` lists both effects, so they read
        -- ONE bus -- In.ar does not consume it, and a second bus would only
        -- carry an identical copy. The two share the `chainOut` gain slot but
        -- are separate nodes, so their levels and pans differ.
        --
        -- One driver, `drv`, clocks both leaves, so they are matched by construction
        -- and it ends the chain when their 2.4 s runs out.
        -- Each branch is its own dry render + send, so its level is folded: the
        -- dry gain multiplies the phrase amp, and the send is divided by it to
        -- keep the wet level at 0.2.
        local function branch(name, deg, tone, level)
            return {
                { name = name .. "DriveP", def = "phrase", to = name .. ".drive", args = {
                    val = sc_lib.param{ x = {0.0, 1.0}, y = {2.0, 25.0} },
                } },
                { name = name .. "AmpP", def = "phrase", to = name .. ".amp", args = {
                    val = sc_lib.param{ x = {0.0, 0.1, 1.0}, y = {0.0, level, 0.0} },
                } },
                {
                    name = name,
                    def  = "distSaturate",
                    to   = name .. "Lp",
                },
                { name = name .. "Lp", def = "lpMoog",
                  to = { "0->" .. name .. "RendL", "1->" .. name .. "RendR", name .. "Wet" },
                  args = { midi = tone } },
                { name = name .. "RendL", def = "renderHoa3", to = "ambi", args = { pos = deg } },
                { name = name .. "RendR", def = "renderHoa3", to = "ambi", args = { pos = deg } },
                { name = name .. "Wet", def = "send2", to = "reverbSend", args = { amp = 0.2 / level } },
            }
        end

        local stages = { { name = "drv", def = "phraseDriver",
                          to = { "b1DriveP", "b1AmpP", "b2DriveP", "b2AmpP" }, args = { dur = 2.4 } } }
        for _, st in ipairs(noise_source("src", { "b1", "b2" }, {})) do stages[#stages + 1] = st end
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
