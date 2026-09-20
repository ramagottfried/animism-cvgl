-- File: proj/svg-score-player/instr/fl.lua
--
-- Flute-role instrument, sketched with sinewave (docs/score-to-sound.md §1.6 --
-- a real flute body is SC-repo work). freq is baked from midi; amp is the
-- drawn breath curve where one is drawn, the dynamics/hairpin level otherwise.
local sc_lib = require("lib.sc")

return {
    dyn = { ppp = 0.05, pp = 0.1, p = 0.2, subp = 0.25, mp = 0.35, mf = 0.5, f = 0.7, ff = 0.85, fff = 1.0 },
    -- "subp" is the export's flush-joined spelling of the authored "sub p".

    on = function(v, r, tick)
        v.data.node = sc_lib.spawn(tick.output, {
            def  = "sinewave",
            args = { sc_lib.phrase{ dur = r.dur, params = {
                         freq = sc_lib.param(r.midi),
                         amp  = r.curves.breath or r.expr,   -- the drawn breath where there is one
                     } },
                     freq_mode = 1,                           -- sinewave reads freq as MIDI
                     outAmpBuf = sc_lib.mix{ encoded = 1.0, reverb = 0.2 } },
        })
    end,
    -- off: the default releases a persistent voice by r.key; a one-shot ends itself.
}
