-- B-format reverb test.
--
-- The claim this cue exists to check by ear: the reverb PRESERVES DIRECTION.
-- A voice sends its ENCODED signal to \bRev, each harmonic is convolved with
-- the matching channel of a B-format IR, and the return goes back onto \ambi --
-- so a source at 90 degrees should reverberate at 90 degrees. An ordinary aux
-- send cannot do that, because the aux tap is deliberately the UNPLACED source.
--
-- How to hear it:
--
--   a s d f   a burst at 0 / 90 / 180 / 270 degrees, WET ONLY (dry muted).
--             The tail should arrive from the key's direction, not from
--             everywhere. That is the whole test -- if all four sound the
--             same, the reverb is working but the direction is not.
--   q w e r   the same four, DRY ONLY. Reference: where the source itself is.
--   v         dry+wet together, at whatever azimuth was last used
--   z         a slow sweep 0 -> 360 in one voice, wet only. The tail should
--             travel; if it sits still, harmonics are being convolved with the
--             wrong IR channel (a wrong ACN order rotates and mirrors rather
--             than failing).
--   g         granubuf, wet only -- the case that needs its \bRevSend to be
--             harmonics 0..3 of its own per-grain encode.
--   0         toggle the reverb node's amp between 0 and 1
--
-- LETTERS, not digits, and no letter used twice. 1-9 are claimed by
-- keyboard_map.lua for direct cue selection and never reach a cue at all, and
-- the four azimuth keys are matched before anything else, so reusing one of
-- them for a second action makes that action unreachable.
--
-- NOTE the reverb is a persistent node started by the boot script (~nodes), so
-- nothing here spawns it. If there is no tail at all, check that first: it
-- reads \bRev at in: ( bRev: 1.0 ) and writes \bRevOut, and its IR buffers are
-- creation arguments (PartConv reads them once, in its constructor).

local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")
package.loaded["sc_id_bus_defs"] = nil -- Force reload for dev
local id_bus_defs = require("sc_id_bus_defs")

---@type cvgl.Cue
local cue = {}

-- Wet and dry are separate gain SLOTS on the same voice, so "wet only" is a
-- level, not a different signal path. That is what makes the comparison fair:
-- `a` and `q` spawn the identical synth and differ only in outAmpBuf.
local WET, DRY = 0.6, 0.8

local lastAzim = 0
local revMuted = false

local function burst(output, azim, dry, wet)
    local ev = {
        def = "noiseSynth",
        args = {
            sc_lib.phrase{
                dur = 2.5,
                params = {
                    -- short attack, long decay: the tail is the thing being
                    -- listened to, so the source must get out of its way
                    amp       = sc_lib.param{ x = {0.0, 0.02, 0.35}, y = {0.0, 1.0, 0.0} },
                    henonFreq = sc_lib.param{ x = {0.0, 1.0}, y = {90.0, 60.0} },
                    lpFreq    = sc_lib.param{ x = {0.0, 1.0}, y = {110.0, 70.0} },
                    downSamp  = sc_lib.param(12000),
                    -- DEGREES, 0 ahead, positive clockwise (90 is RIGHT)
                    pan       = sc_lib.param(azim),
                },
            },
            henon_freq_mode = 1,
            outAmpBuf = id_bus_defs.mix({ encoded = dry, bRevSend = wet }),
        },
    }
    sc_lib.spawn(output, ev)
    return ev
end

function cue.init(outputBundle, stateBundle, pieceTime)
    printc("green", "b-format reverb test")
    printc("green", "  a s d f  wet only  @ 0/90/180/270 deg  <- the actual test")
    printc("green", "  q w e r  dry only  @ 0/90/180/270 deg  <- reference")
    printc("green", "  v dry+wet   z sweep   g granubuf   0 mute toggle")
end

function cue.update(event, analysis, outputBundle, stateBundle, cueTime, pieceTime, source)
    if source ~= "key" or event:get("/key/state", 0) ~= 1 then return end

    local key = event:get("/key/name", "?")
    local wetKeys = { ["a"] = 0, ["s"] = 90, ["d"] = 180, ["f"] = 270 }
    local dryKeys = { q = 0, w = 90, e = 180, r = 270 }

    if wetKeys[key] then
        lastAzim = wetKeys[key]
        burst(outputBundle, lastAzim, 0.0, WET)
        printc("cyan", "wet only @ " .. lastAzim .. " deg")

    elseif dryKeys[key] then
        lastAzim = dryKeys[key]
        burst(outputBundle, lastAzim, DRY, 0.0)
        printc("cyan", "dry only @ " .. lastAzim .. " deg")

    elseif key == "v" then
        burst(outputBundle, lastAzim, DRY, WET)
        printc("cyan", "dry + wet @ " .. lastAzim .. " deg")

    elseif key == "z" then
        -- One voice, one phrase, pan swept the whole way round. A moving source
        -- is a harder test than four static ones: it fails visibly if the
        -- harmonics are convolved out of order, because the tail stops tracking.
        local ev = {
            def = "noiseSynth",
            args = {
                sc_lib.phrase{
                    dur = 8.0,
                    params = {
                        amp       = sc_lib.param{ x = {0.0, 0.05, 0.9, 1.0}, y = {0.0, 1.0, 1.0, 0.0} },
                        henonFreq = sc_lib.param(80.0),
                        lpFreq    = sc_lib.param(100.0),
                        downSamp  = sc_lib.param(12000),
                        pan       = sc_lib.param{ x = {0.0, 1.0}, y = {0.0, 360.0} },
                    },
                },
                henon_freq_mode = 1,
                outAmpBuf = id_bus_defs.mix({ encoded = 0.0, bRevSend = WET }),
            },
        }
        sc_lib.spawn(outputBundle, ev)
        printc("cyan", "sweep 0 -> 360, wet only, 8s")

    elseif key == "g" then
        -- granubuf places its own signal per grain, and its \bRevSend is
        -- harmonics 0..3 of that same order-3 encode -- no second granulator.
        -- This is the path that only exists since ~renderSlot took a name.
        local ev = {
            def = "granubuf",
            args = {
                sc_lib.phrase{
                    dur = 4.0,
                    params = {
                        trigRate = sc_lib.param(0.02),
                        dur      = sc_lib.param(0.12),
                        rate     = sc_lib.param(1.0),
                        pos      = sc_lib.param{ x = {0.0, 1.0}, y = {0.0, 1.0} },
                        amp      = sc_lib.param(0.5),
                        pan      = sc_lib.param{ x = {0.0, 1.0}, y = {0.0, 270.0} },
                    },
                },
                outAmpBuf = id_bus_defs.mix({ encoded = 0.0, bRevSend = WET }),
            },
        }
        sc_lib.spawn(outputBundle, ev)
        printc("cyan", "granubuf, wet only -- needs a buf/envBuf set to be audible")

    elseif key == "0" then
        -- The reverb is persistent and belongs to the boot script, so it is not
        -- ours to free -- mute it. \amp is a plain lagged control on the def.
        -- One key toggling, rather than two: every digit but 0 is claimed for
        -- cue selection and would never arrive here.
        revMuted = not revMuted
        sc_lib.set_persistent(outputBundle, {
            node_id = id_bus_defs.bformatReverb.id,
            args = { amp = revMuted and 0.0 or 1.0 },
        })
        printc("yellow", revMuted and "reverb MUTED (amp 0)" or "reverb on (amp 1)")
    end
end

return cue
