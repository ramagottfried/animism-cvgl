-- File: proj/svg-score-player/instr/mod.lua
--
-- Noise-synth instrument for a curve-only stave: r.curves.env is the drawn
-- filter shape, ranged into noiseSynth's lpFreq (MIDI) before spawning.
local sc_lib = require("lib.sc")

return {
    dyn = { niente = 0, ppp = 0.05, pp = 0.1, p = 0.2, subp = 0.25, mp = 0.35, mf = 0.5, f = 0.7, ff = 0.85, fff = 1.0, sfz = 1.0 },
    -- Every name a hairpin can end on must be here: an end the table cannot name resolves
    -- to the held level, which makes the wedge flat.
    -- "subp" is the export's flush-joined spelling of the authored "sub p".

    on = function(v, r, tick)
        -- A range-clef curve is 0..1 as drawn; noiseSynth's lpFreq is MIDI (the
        -- body does .midicps), so the drawn 0..1 alone would be a filter at 8-9 Hz: silence.
        local lp = r.curves.env
        if lp then lp.offset, lp.scale = 40, 60 end   -- 0..1 -> MIDI 40..100
        -- The clock, then (where a curve is drawn) one phrase stage for lpFreq, then the
        -- source and its render onto the 3rd-order bus. freeGroup: when the driver's
        -- dur runs out it takes the render with it; it is also what a released gate does.
        local stages = { 
            { name = "drv", def = "phraseDriver", args = { dur = r.dur } } 
        }
        if lp then 
            stages[#stages + 1] = { 
                name = "lpFreqP", def = "phrase", inputs = "drv", args = { val = lp } 
            } 
        end

        stages[#stages + 1] = { 
            name = "src", def = "noiseSynth", 
            inputs = false,
                                
            map = lp and { lpFreq = "lpFreqP" } or nil,
            -- henonFreq/downSamp have no default of their own (0 = a
            -- frozen generator); downSamp 0 is "bypass".
            args = { 
                amp = 0.6, 
                henonFreq = 8000, 
                downSamp = 0,
                doneAction = sc_lib.done.freeGroup 
            }
        }
        stages[#stages + 1] = { 
            def = "renderHoa3", 
            to = "ambi", 
            inputs = "src", 
            args = { pos = 0 } 
        }
        v.data.node = sc_lib.chain(tick.output, { stages = stages })
    end,
    -- off: the default releases a persistent voice by r.key; a one-shot ends itself.
}
