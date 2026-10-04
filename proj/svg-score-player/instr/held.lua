-- File: proj/svg-score-player/instr/held.lua
--
-- A HELD instrument: the example of the Lua-driven path in
-- docs/score-to-sound.md §2.4. Where instr/foo.lua bakes the drawn curve into
-- a one-shot spawn, this one keeps a persistent node alive for the member's
-- whole span and drives it every tick from the score at the transport's
-- current time -- so a scrubbed, warped or held `scoreTime` is followed, and
-- live input could be mixed in at the same place.
--
-- WHO KEEPS TRACK OF THE NODE ID
--
--   Nobody here. The player mints `r.key` ("mod.curve.3") for every voice of
--   an instrument that has a `hold`, and that string is the only handle the
--   instrument needs:
--
--     chain{ key = r.key }              asks the engine for a node id under
--                                       that key (sc:persistentID(key, true))
--                                       and builds the chain's GROUP with it;
--     set_persistent{ key = r.key }     looks the id up and sends /n_set to
--                                       the group, which reaches every stage;
--     kill(output, r.key)               looks it up, frees the group, and drops
--                                       the key client-side at once.
--
--   The engine drops the key on its own when scsynth reports /n_end -- a
--   node that ended ITSELF (its driver's dur ran out, or its gate released) -- after which
--   `sc:persistentID(key, false)` is -1 and set_persistent warns "unknown
--   key" every tick. That is why a held voice has no phraseDriver: there
--   is no dur to run out, so the node lives exactly until `off` says so. The id
--   chain returns is kept in `v.data.node` only for things that
--   take a raw id (sc_lib.order's before/after -- it is the group's); the key is the durable name.
--
--   `off` below is what SvgScore.defaultOff does, written out: check the key
--   is still registered before freeing, so a node that somehow ended early is
--   left alone rather than a stale id being freed under a new synth.

local sc_lib = require("lib.sc")

return {
    dyn = { niente = 0, ppp = 0.05, pp = 0.1, p = 0.2, subp = 0.25, mp = 0.35, mf = 0.5, f = 0.7, ff = 0.85, fff = 1.0, sfz = 1.0 },
    -- Every name a hairpin can end on must be here: an end the table cannot name resolves
    -- to the held level, which makes the wedge flat.
    -- "subp" is the export's flush-joined spelling of the authored "sub p".

    -- Spawn with the score's values at the onset; from here on `hold` owns
    -- amp and lpFreq, so neither is baked as an envelope.
    on = function(v, r, tick)
        -- A keyed CHAIN: the key names the group, so hold's set_persistent
        -- reaches noiseSynth through it and off's kill frees the render too.
        -- Both controls are plain, so there is no phrase stage and no driver: a held
        -- voice ends only when `off` frees the group.
        v.data.node = sc_lib.chain(tick.output, { key = r.key, stages = {
            {
                name = "src", def = "noiseSynth",
                inputs = false,
                args = {
                    lpFreq = 40 + 60 * (r.score:curve(r.inst, "env", tick.scoreTime) or 0.5),
                    amp = r.score:expression(r.inst, tick.scoreTime),
                    henonFreq = 8000,
                    downSamp = 0,
                    doneAction = sc_lib.done.freeGroup,
                },
            },
            {
                def = "renderHoa3",
                inputs = "src",
                to = "ambi",
                args = { pos = 0 },
            },
        } })
    end,

    -- Every tick while the member sounds: read the score where the transport
    -- is NOW and pin the node there. The controls are plain, so each /n_set
    -- replaces the value outright (§2.4 "pins").
    hold = function(v, r, tick)
        local env = r.score:curve(r.inst, "env", tick.scoreTime)   -- 0..1 as drawn, nil off the stave
        local args = { amp = r.score:expression(r.inst, tick.scoreTime) }
        if env then args.lpFreq = 40 + 60 * env end  -- noiseSynth's lpFreq is MIDI
        sc_lib.set_persistent(tick.output, { key = r.key, args = args })
    end,

    -- The member's end, or player:stop() (tick.source == "stop"). Free by
    -- key; a key the engine has already reclaimed on /n_end reads -1 here
    -- and is left alone.
    off = function(v, r, tick)
        local id = sc:persistentID(r.key, false)
        if id and id >= 0 then sc_lib.kill(tick.output, r.key) end
        v.data.node = nil
    end,
}
