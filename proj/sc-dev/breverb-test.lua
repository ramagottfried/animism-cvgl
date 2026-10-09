-- B-format reverb test.
--
-- The claim this cue exists to check by ear: the reverb PRESERVES DIRECTION.
-- A voice sends its ENCODED signal to \bRev (a renderHoa1 stage, then a send to bRev), each harmonic is convolved with
-- the matching channel of a B-format IR, and the return goes back onto \ambi --
-- so a source at 90 degrees should reverberate at 90 degrees. A send of the
-- unplaced source cannot do that; this one sends the ENCODED signal.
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
-- reads \bRev and writes \bRevOut, and its IR buffers are
-- creation arguments (PartConv reads them once, in its constructor).

local lib = require("lib.utils")
package.loaded["lib.sc"] = nil -- Force reload for dev
local sc_lib = require("lib.sc")

---@type cvgl.Cue
local cue = {}

-- noiseSynth writes raw mono; each voice is a chain: src -> renderHoa3 -> ambi
-- (dry, only when dry > 0) and src -> renderHoa1 -> send to bRev (wet, only when
-- wet > 0). Render stages have no gain, so DRY level is folded into the
-- source's amp and WET is a send level. That keeps the comparison fair: `a` and
-- `q` are the identical source and differ only in which stages exist.
local WET, DRY = 0.6, 0.8

local lastAzim = 0
local revMuted = false

local function burst(output, azim, dry, wet)
    -- Dry level lives in the source amp; the wet send is relative to that
    -- already-scaled source, so divide it back out (1 when there is no dry).
    local scale = dry > 0 and dry or 1.0
    -- the source writes to the dry render and/or the wet encode, whichever are wanted
    local srcTo = {}
    if dry > 0 then srcTo[#srcTo + 1] = "rend" end
    if wet > 0 then srcTo[#srcTo + 1] = "enc1" end
    local stages = {
        { name = "drv", def = "phraseDriver", to = { "ampP", "henonP", "lpP" }, args = { dur = 2.5 } },
        -- short attack, long decay: the tail is the thing being
        -- listened to, so the source must get out of its way
        { name = "ampP", def = "phrase", to = "src.amp",
          args = { val = sc_lib.param{ x = {0.0, 0.02, 0.35}, y = {0.0, scale, 0.0} } } },
        { name = "henonP", def = "phrase", to = "src.henonFreq",
          args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {90.0, 60.0} } } },
        { name = "lpP", def = "phrase", to = "src.lpFreq",
          args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {110.0, 70.0} } } },
        { name = "src", def = "noiseSynth", to = srcTo,
          args = {
            downSamp = 12000,
            henon_freq_mode = 1,
            doneAction = sc_lib.done.freeGroup,
        } },
    }
    -- DEGREES, 0 ahead, positive clockwise (90 is RIGHT)
    if dry > 0 then
        stages[#stages + 1] = { name = "rend", def = "renderHoa3", to = "ambi", args = { pos = azim } }
    end
    if wet > 0 then
        stages[#stages + 1] = { def = "renderHoa1", name = "enc1", to = "wet", args = { pos = azim } }
        -- wet / scale: the send reads a source already multiplied by dry
        stages[#stages + 1] = { name = "wet", def = "send4", to = "bRev", args = { amp = wet / scale } }
    end
    local ev = { stages = stages }
    sc_lib.chain(output, ev)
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
        -- The swept position is a phrase stage mapped onto renderHoa1's pos;
        -- wet only, so no ambi render and the source amp is left alone.
        local ev = { stages = {
            { name = "drv",  def = "phraseDriver", to = { "panP", "ampP" }, args = { dur = 8.0 } },
            { name = "panP", def = "phrase", to = "enc1.pos", args = {
                val = sc_lib.param{ x = {0.0, 1.0}, y = {0.0, 360.0} },
            } },
            { name = "ampP", def = "phrase", to = "src.amp", args = {
                val = sc_lib.param{ x = {0.0, 0.05, 0.9, 1.0}, y = {0.0, 1.0, 1.0, 0.0} },
            } },
            { name = "src", def = "noiseSynth", to = "enc1",
              args = {
                henonFreq = 80.0,
                lpFreq = 100.0,
                downSamp = 12000,
                henon_freq_mode = 1,
                doneAction = sc_lib.done.freeGroup,
            } },
            { def = "renderHoa1", name = "enc1", to = "wet" },
            { name = "wet", def = "send4", to = "bRev", args = { amp = WET } },
        } }
        sc_lib.chain(outputBundle, ev)
        printc("cyan", "sweep 0 -> 360, wet only, 8s")

    elseif key == "g" then
        -- granubuf reads its per-grain order-3 gains from the "pan" stage (a
        -- renderHoa3 with gainsMode = 1), and its \bRevSend is harmonics 0..3 of that
        -- same order-3 encode -- no second granulator.
        -- a send4 stage (to = "bRev") reads the first four channels of granubuf's 16 (the order-1
        -- prefix) straight off "src" (src.to = "wet"); no dry render, so wet only.
        local ev = { stages = {
            { name = "drv", def = "phraseDriver", to = { "posP", "panP" }, args = { dur = 4.0 } },
            { name = "posP", def = "phrase", to = "src.pos",
              args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {0.0, 1.0} } } },
            { name = "panP", def = "phrase", to = "pan.pos",
              args = { val = sc_lib.param{ x = {0.0, 1.0}, y = {0.0, 270.0} } } },
            { name = "pan", def = "renderHoa3", to = "src", args = { gainsMode = 1 } },
            { name = "src", def = "granubuf", to = "wet",
              args = {
                trigRate = 0.02,
                dur      = 0.12,
                rate     = 1.0,
                amp      = 0.5,
            } },
            { name = "wet", def = "send4", to = "bRev", args = { amp = WET } },
        } }
        sc_lib.chain(outputBundle, ev)
        printc("cyan", "granubuf, wet only -- needs a buf/envBuf set to be audible")

    elseif key == "0" then
        -- The reverb is persistent and belongs to the boot script, so it is not
        -- ours to free -- mute it. \amp is a plain lagged control on the def.
        -- One key toggling, rather than two: every digit but 0 is claimed for
        -- cue selection and would never arrive here.
        revMuted = not revMuted
        sc_lib.set_persistent(outputBundle, {
            node_id = sc_lib.node("convBFormat").id,
            args = { amp = revMuted and 0.0 or 1.0 },
        })
        printc("yellow", revMuted and "reverb MUTED (amp 0)" or "reverb on (amp 1)")
    end
end

return cue
