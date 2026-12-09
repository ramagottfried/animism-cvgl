-- lib.sc: the Lua side of the SuperCollider spawn/param/chain API. This file is
-- only a facade: the code lives in lib/sc/*.lua, one submodule per concern.
--
--   core   OSC prefix + message counter, group/key resolution, buffer helpers
--   phrase Phrase (offset/scale/envelope), built by sc_lib.phrase{...}
--   args   buffer pool, synth_controls manifest and checks, describe, resolve_args
--   sends  the generated send map and `to =` resolution
--   nodes  spawn, spawn_persistent, set, kill, release, order,
--          spawnGroup, done, node
--   chain  chain()

local M = {}

-- Cue scripts clear package.loaded["lib.sc"] and re-require to pick up live
-- edits. Clearing every submodule too keeps that working for an edit to any of
-- them, and keeps the "fresh state on reload" semantics (warn-once tables, the
-- manifest, the send map) the single file had.
for _, name in ipairs({ "core", "phrase", "args", "sends", "nodes", "chain", "defs", "rbj", "patch" }) do
    package.loaded["lib.sc." .. name] = nil
end

local core = require("lib.sc.core")
local sc_phrase = require("lib.sc.phrase")
local args = require("lib.sc.args")
local sends = require("lib.sc.sends")
local nodes = require("lib.sc.nodes")
local chain = require("lib.sc.chain")
local patch = require("lib.sc.patch")

--- Spawns a SuperCollider synth with automatic buffer allocation.
--- Use this for control-rate buffers (envelopes, sequences) attached to a synth.
-- @param output (userdata) The MapOSC bundle to write commands to.
-- @param params (table) Configuration:
--    - def (string): SynthDef name. NOTE: the key is `def`, not `name`.
--    - node_id (int, optional): Explicit node ID (defaults to auto-generated)
--    - group (string|int, optional): Target group -- a name from the boot
--         script's ~groups ("fx", "source", "decode", ...) or a raw group ID.
--         Defaults to the voice group (see sc:voiceGroup()); do NOT pass the
--         raw ID 1, that is where the persistent fx synths live and the app
--         clears its own group at startup. Ignored if before=/after= is given.
--    - before / after (int|string, optional): Place the synth immediately
--         before/after another node, named by its node ID or the `key` it was
--         spawn_persistent'd with. Overrides `group`.
--    - action (int, optional): Add Action (0=head, 1=tail, 2=before, 3=after,
--         4=replace; defaults to 0). Raw escape hatch -- before=/after= is the
--         friendlier way to get 2/3.
--    - args (table, optional): Synth control arguments { freq=440, amp=0.5 }
--    - to (string, optional): a ~sends destination; sets args.out to its bus
--         (the def must offer `out:` at the destination's width; `to` plus
--         args.out, an unknown destination or a width mismatch refuses the spawn).
--    - buffers (table, optional): Buffers to allocate and set.
--         Key = Synth argument name for the buffer number.
--         Value = Array of floats OR { data={...}, channels=1 }


-- core
M.message_counter = core.message_counter   -- a snapshot at load: the live counter is lib.sc.core's
M.pad_to = core.pad_to
M.set_buffer = core.set_buffer
M.alloc_buffer = core.alloc_buffer
M.sampleIds = core.sampleIds

-- param
M.is_phrase = sc_phrase.is_phrase
M.phrase = sc_phrase.phrase

-- args
M.configure_pool = args.configure_pool
M.set_synth_controls = args.set_synth_controls
M.describe = args.describe
M.resolve_args = args.resolve_args
M.process_args = args.process_args

-- sends
M.set_send_map = sends.set_send_map

-- nodes
M.spawn = nodes.spawn
M.spawn_persistent = nodes.spawn_persistent
M.set = nodes.set
M.kill = nodes.kill
M.release = nodes.release
M.order = nodes.order
M.done = nodes.done
M.spawnGroup = nodes.spawnGroup
M.node = nodes.node

-- chain
M.chain = chain.chain
M.bus = chain.bus

--- PROTOTYPE. A chain written as expressions: a stage's output is a value, and
--- using it makes the connection. `p.<def>([name], [inlet signals...], [args])`;
--- a control given a signal is mapped from it; `*` `+` `-` between signals and
--- numbers make the maths stages; `p:stages(out, "mainPre")` is the stage list
--- for `sc_lib.chain`. See lib/sc/patch.lua.
---
--- ```lua
--- local p = sc_lib.patch()
--- local t     = p.phraseDriver{ loop = 1, dur = 4 }
--- local car   = p.phrase(t, sc_lib.phrase(110))
--- local index = p.phrase(t, sc_lib.phrase{ y = { 1, 8 } })
--- local modHz = car * 2
--- local mod   = p.fbSine{ freq = modHz }
--- local out   = p.fbSine{ freq = car + mod * (modHz * index) }
--- sc_lib.chain(output, { key = "fm", stages = p:stages(out, "mainPre") })
--- ```
M.patch = patch.new

return M

--[[
    USAGE EXAMPLES
    --------------

    -- Bind to `sc_lib`, NOT `sc`: the global `sc` is the C++/FFI manager that
    -- this module itself calls into (sc:nextID, sc:poolBufferFor). Shadowing it
    -- with the module breaks every function in here.
    local sc_lib = require("lib.sc")

    -- The SynthDef key is `def`. Passing `name` warns and is treated as `def`;
    -- passing neither falls back to SuperCollider's "default" synth.

    -- 1. A curve goes through a `d.phrase` chain stage under `val`, built with
    --    sc_lib.phrase{...}: it expands into the phrase def's offset/scale/
    --    xBuf/yBuf controls, the x table closed with an end mark and both
    --    halves written into the same bundle. Do not hand-write the xBuf/yBuf
    --    pair: see the notes above `Phrase` (lib/sc/phrase.lua) for what goes
    --    wrong if the x table is left open or the two halves arrive separately.
    --    Controls of the phrase def itself (modDepth, loop, ...) can ride on the
    --    spec; d.phrase lifts them into the stage args.
    local d = require("lib.sc.defs")
    sc_lib.chain(output, {
        stages = {
            d.phrase("env", sc_lib.phrase{ x = {0.0, 0.5}, y = {12500, 100}, modDepth = 0.2 },
                { to = "src.freq" }),
            d.phrase("amp", { val = sc_lib.phrase{ {0, 0.7}, {0.5, 0.5}, {1.0, 0.0} },  -- pair list
                loop = 1 }, { to = "src.amp" }),
            d.sineSlider("src", {}, { to = "main" }),
        },
    })

    -- 2. A Phrase's envelope is plain x/y arrays carrying lib.vector's
    --    metatable, so elementwise manipulation needs no extra API.
    local p = sc_lib.phrase(percEnvs.amp[0])   -- {x=..., y=...} loads directly
    p.env.y = p.env.y * 0.8

    -- 3. Curves are baked client-side; the `phrase` def only interpolates linearly.
    local curved = sc_lib.phrase{ x = {0, 1}, y = {0, 1} }:resample(32, easing.inQuad)

    -- 4. Updating a live voice. Buffer args reuse the slot the node already
    --    owns, so this is one /b_setn per envelope, no new pool slot -- but a
    --    Phrase's offset/scale/interp are its own value, not a buffer pointer,
    --    so they are resent via /n_set every time regardless. Set the stage's
    --    `val` the same way as at spawn:
    sc_lib.set(output, "env_7", {
        val = sc_lib.phrase{ x = {0, 1}, y = {1, 0} }
    })

    -- 5. A plain table arg is still pooled, under its own name -- use this for
    --    vectors that are not breakpoint pairs (routing mixes, lookup tables).
    sc_lib.spawn(output, {
        def  = "granubuf",
        args = { bufNum = { 1, 0.25 } }
    })

    -- 6. Buffers larger than a pool slot (128 frames) still go through
    --    `buffers`, which allocates per node. Note /b_alloc is asynchronous.
    sc_lib.spawn(output, {
        def = "mySynth",
        args = { freq = 440 },
        buffers = { wavetable = long_array }
    })

    -- 7. "Why is this silent." `describe` takes the same table as `spawn`, so
    --    there is no second copy of the def name to keep in sync. It prints
    --    where each param's value actually comes from and counts the ones that
    --    will be silent -- an unset phrase param reading the null buffer, or a
    --    forgotten bufNum.
    local params = { def = "noiseSynth", args = { dur = 5, ampEnv = p } }
    sc_lib.describe(params)
    sc_lib.spawn(output, params)

    --    A bare def shows its resting state -- what the defaults alone would
    --    do, which is how to read a SynthDef you have just written.
    sc_lib.describe("noiseSynth")

    -- 8. Group and order. `group` takes a name from the boot script's
    --    ~groups ("fx", "source", "decode", ...); before=/after= place a
    --    voice relative to another node instead, by node ID or persistent
    --    key, and override `group` if both are given.
    sc_lib.spawn(output, { def = "reverbTap", group = "fx" })

    local granu_id = sc_lib.spawn(output, { def = "granubuf" })
    sc_lib.spawn(output, { def = "filter", args = { in_bus = someBus }, after = granu_id })

    -- `order` repositions an already-running node -- no rebuild, no gap.
    sc_lib.order(output, "granu_7", { before = "rev_send" })
    sc_lib.order(output, granu_id, { group = "fx", tail = true })

    -- 9. Chains. `chain` assembles several defs into one logical voice: a
    --    fresh group holds every stage, private buses carry the signal from
    --    each to the next, and the stages run in list order.
    --
    --    Two SynthDef-side controls make this work, and both are generated
    --    rather than hand-written: a def offering `out: sig` to
    --    ~synthOutputWrapper gets an `out` bus control, and one offering
    --    ~synthInputWrapper `in: 1` -- a private chain bus, unconnected
    --    until chain wires it -- gets the usual `in`. Both default to -1, "not
    --    connected", which reads and writes as silence, so a stage spawned on
    --    its own to audition it does not arrive at hardware channel 0.
    local chain_id = sc_lib.chain(output, {
        group  = "source",
        stages = {
            { name = "src", def = "noiseSynth",   to = "dist", args = { freq = 220 } },
            { name = "dist", def = "distSaturate", args = { drive = 0.4 } },
        },
    })

    --    The WRITER declares every connection: a stage's `to` names the stages
    --    that read it, so one source can feed several effects in parallel --
    --    off ONE bus, since In.ar does not consume one. A list is fan-out. No `to`
    --    means the output is not connected (silence); there is no "previous
    --    stage" default. `"stage"` fills that stage's `in`, `"stage.in2"` its
    --    second input, `"stage.freq"` maps a 1-wide output onto a control. A
    --    `{ bus = "name", to = {...} }` entry is a named bus several writers
    --    can share by giving it as their `to`.
    sc_lib.chain(output, {
        stages = {
            { name = "src", def = "noiseSynth", to = { "d1", "d2" } },
            { name = "d1", def = "distSaturate", args = { ... } },
            { name = "d2", def = "distSaturate", args = { ... } },
        },
    })

    --    NOTHING FREES A CHAIN AUTOMATICALLY, exactly as with a persistent
    --    voice. An unkeyed chain no stage can end warns once. The endings:
    --      timed        a phraseDriver with loop 0, or envAR, carrying
    --                   `sc_lib.done.freeGroup`: the chain's length is a
    --                   musical property, not a timer on this side.
    --      released     envADSR with gate = 1 and doneAction = freeGroup; end it
    --                   with `sc_lib.set(output, key, { gate = 0 })`: release,
    --                   then free (needs a `key`). `sc_lib.release(output, key)`
    --                   is the linkFade ending: it fades the `fade` nodes
    --                   (fadeGate 0), never sends `gate`, and kills a chain
    --                   with none.
    --      sample end   bufPlayer with doneAction = freeGroup.
    --      silence      a freeWhenSilent stage: frees the group once its inlet
    --                   has been quiet for `time`, so delay/reverb tails ring
    --                   out (envelopes then keep doneAction 0).
    --      hard         `sc_lib.kill(output, key)` frees every stage.
    --    `sc_lib.done` mirrors SuperCollider's Done class and throws on an
    --    unknown name, because `doneAction = nil` would quietly leave the
    --    chain running.
    sc_lib.kill(output, chain_id)

    --    A chain that could not be built returns nil and emits nothing --
    --    there is no half-built state to clean up. The reasons are an
    --    exhausted bus pool (raise the count in the boot script's
    --    packChainBusPool), an unresolvable before=/after=, or a stage whose
    --    buffers the pool could not serve.
]]
