-- File: proj/svg-score-player/instr/fl.lua
--
-- Flute-role instrument, sketched with sine (docs/score-to-sound.md §1.6 --
-- a real flute body is SC-repo work). freq is the note's pitch function
-- (flat, or the drawn gliss); amp is the drawn breath curve where one is drawn, the
-- dynamics/hairpin level otherwise.
local sc_lib = require("lib.sc")

return {
    dyn = { niente = 0, ppp = 0.05, pp = 0.1, p = 0.2, subp = 0.25, mp = 0.35, mf = 0.5, f = 0.7, ff = 0.85, fff = 1.0, sfz = 1.0 },
    -- Every name a hairpin can end on must be here: an end the table cannot name resolves
    -- to the held level, which makes the wedge flat.
    -- "subp" is the export's flush-joined spelling of the authored "sub p".

    on = function(v, r, tick)
        -- A phrased voice as a chain: the driver is the clock, one `phrase` stage per
        -- curve reads it, and `sine`'s plain controls are mapped onto their buses.
        -- The driver is one-shot, so at the end of dur it frees the whole group
        -- (doneAction 14 by default), render and send stages included.
        v.data.node = sc_lib.chain(tick.output, { stages = {
            { name = "drv", def = "phraseDriver", args = { dur = r.dur } },
            {
                name = "freqP", def = "phrase",
                inputs = "drv",
                args = { val = sc_lib.param(r.pitch) },   -- flat midi, or the drawn gliss
            },
            {
                name = "ampP", def = "phrase",
                inputs = "drv",
                args = { val = sc_lib.param(r.curves.breath or r.expr) },
            },
            {
                name = "src", def = "sine",
                inputs = false,
                map = { freq = "freqP", amp = "ampP" },
                args = {
                    freq_mode = 1,   -- sine reads freq as MIDI
                    doneAction = sc_lib.done.freeGroup,
                },
            },
            {
                def = "renderHoa3",
                inputs = "src",
                to = "ambi",
                args = { pos = 0 },
            },
            {
                def = "sendDup2",
                inputs = "src",
                to = "reverbSend",
                args = { amp = 0.2 },
            },
        } })
    end,
    -- off: the default releases a persistent voice by r.key; a one-shot ends itself.
}
