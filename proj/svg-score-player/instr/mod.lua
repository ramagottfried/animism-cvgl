-- File: proj/svg-score-player/instr/mod.lua
--
-- Noise-synth instrument for a curve-only stave: r.curves.env is the drawn
-- filter shape, ranged into noiseSynth's lpFreq (MIDI) before spawning.
local sc_lib = require("lib.sc")

return {
    dyn = { ppp = 0.05, pp = 0.1, p = 0.2, subp = 0.25, mp = 0.35, mf = 0.5, f = 0.7, ff = 0.85, fff = 1.0 },
    -- "subp" is the export's flush-joined spelling of the authored "sub p".

    on = function(v, r, tick)
        -- A range-clef curve is 0..1 as drawn; noiseSynth's lpFreq is MIDI (the
        -- body does .midicps), so the drawn 0..1 alone would be a filter at 8-9 Hz: silence.
        local lp = r.curves.env
        if lp then lp.offset, lp.scale = 40, 60 end   -- 0..1 -> MIDI 40..100
        v.data.node = sc_lib.spawn(tick.output, {
            def  = "noiseSynth",
            args = { sc_lib.phrase{ dur = r.dur, params = { lpFreq = lp, amp = sc_lib.param(0.6) } },
                     -- henonFreq/downSamp have no default of their own (offset 0 = a
                     -- frozen generator); downSamp 0 is "bypass".
                     henonFreq = sc_lib.param(8000),
                     downSamp  = sc_lib.param(0),
                     outAmpBuf = sc_lib.mix{ encoded = 1.0 } },
        })
    end,
    -- off: the default releases a persistent voice by r.key; a one-shot ends itself.
}
