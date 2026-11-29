---@meta
-- LuaLS annotations for the lib.sc stage and spawn API, hand-written. The
-- generated half (SynthDefName, SynthBusName, SynthNodeName, SynthArgs.<def>,
-- SynthDefs) is proj/<name>/synth_types.lua, written by the SC boot.
-- Nothing requires this file at runtime.

---@alias SynthTarget SynthBusName|SynthNodeName|string  -- `|string` keeps "stage.control", "stage.in2" and "k->name" legal

--- What sc_lib.phrase{...} returns (lib/sc/phrase.lua). Under the phrase def's
--- `val` it expands into offset/scale/xBuf/yBuf; `extra` carries the
--- spec's pass-through controls, which d.phrase lifts into the stage args.
---@class PhraseSpec
---@field offset number
---@field scale number
---@field interp? number|boolean
---@field env? { x: number[], y: number[] }
---@field bezier? string  -- a loaded Bezier buffer's name; expand resolves it to bezierBuf
---@field window? number[]  -- bezier only: { p0, p1 }; expand sends winOffset/winScale
---@field extra? table<string, number>  -- pass-through phrase-def controls (modDepth, loop, ...); not emitted by expand
---@field resample fun(self: PhraseSpec, n?: integer, ease?: EasingFn): PhraseSpec
---@field reverse fun(self: PhraseSpec): PhraseSpec
---@field withoutBezier fun(self: PhraseSpec): PhraseSpec  -- the same phrase holding at its offset
---@field resolveBezier fun(self: PhraseSpec, base: string): integer|nil, string|nil  -- bufnum, or nil and why
---@field expand fun(self: PhraseSpec, base: string): table<string, any>  -- the def controls this param sets, offset/scale/xBuf/yBuf (base names the args key in messages only)

--- The table form of sc_lib.phrase{...}: an envelope as x/y (or time/val)
--- arrays, or as {phase, value} pairs in the array part; offset/scale alone
--- is a plain base value with no envelope. y/val alone (or a bare number list)
--- generates x as sequence steps 0..n-1.
---@class PhraseSpecInput: PhraseSpecControls   -- the pass-through controls (modDepth, loop, ...) are generated into synth_types.lua
---@field x? number[]                 -- phase of each point, 0..1, never decreasing
---@field y? number[]                 -- value at each point
---@field time? number[]              -- alias for x
---@field val? number[]               -- alias for y
---@field bezier? string              -- a Bezier buffer the boot script loaded and shared (/sampleMap), by name; no x/y with it
---@field window? number[]             -- bezier only: { p0, p1 }, the bezier phases read over 0..1 (p1 < p0 backwards)
---@field offset? number              -- added after scale; default 0
---@field scale? number               -- multiplies the envelope; default 1 (0 pins the param at offset)
---@field interp? 0|1|boolean         -- 0 stepped, 1 linear
---@field norm? boolean              -- spread x to end at phase 1 (for a phraseDriver); off by default
---@field [integer] { [1]: number, [2]: number }|number  -- {phase, value} pair form, or bare y values (x generated)

--- Second argument of sc_lib.phrase, for a synth that does not use the
--- xBuf / yBuf names, or to set interp on a spec that has none.
---@class PhraseSpecOpts
---@field time_key? string
---@field val_key? string
---@field interp? 0|1|boolean

--- A stage's `to`: the array part is its main `out`; a named key `k` routes the
--- def's `<k>Out` control (phraseDriver's `doneOut`): `{ "saw.freq", done = "fade.incr" }`.
---@class SynthNamedOuts: SynthTarget[]
---@field [string] SynthTarget|SynthTarget[]

--- One entry of a chain's `stages` list (see lib/sc/chain.lua).
---@class SynthStage
---@field name? string                 -- lets other stages say `to = "name"`, and indexes the returned ids
---@field def SynthDefName
---@field to? SynthTarget|SynthTarget[]|SynthNamedOuts
---@field args? table                  -- the def's controls; d.<def>(name, args) types them per def

--- A stage minus its name, def and args: the third parameter of d.<def>(name, args, opts).
---@class SynthStageOpts
---@field to? SynthTarget|SynthTarget[]|SynthNamedOuts

--- A named summing point inside a chain: `{ bus = "harm", to = "vocoder.in2" }`.
---@class SynthChainBus
---@field bus string
---@field to? SynthTarget|SynthTarget[]

--- A stage list; a nested list is spliced in place by sc_lib.chain.
---@alias SynthStageList (SynthStage|SynthChainBus|SynthStageList)[]

---@class SynthChainCfg
---@field key? string
---@field fade? number|false  seconds; keyed chains fade by default (0): every write outside the chain goes through a linkFade node, so sc_lib.release (fadeGate 0) fades then frees; envelopes are ended with set(output, key, { gate = 0 }) and their own doneAction; set(..., { fadeTime = x, fadeCurve = c }) presets time and Env curve (default -4); release(output, key, t, curve) overrides. `false` opts out
---@field stages SynthStageList
---@field group? string|integer
---@field before? integer|string
---@field after? integer|string
---@field action? integer

--- The params table of spawn / spawn_persistent / spawnGroup (see lib/sc/nodes.lua).
---@class SynthSpawnParams
---@field def SynthDefName
---@field key? string                  -- spawn_persistent only
---@field node_id? integer
---@field group? string|integer      -- a ~groups name or raw ID; default sc:voiceGroup(). Never 1 (the boot script's fx). Ignored if before/after given
---@field before? integer|string       -- place just before this node ID or persistent key; overrides group
---@field after? integer|string        -- place just after this node ID or persistent key; overrides group
---@field action? integer              -- raw add action (0 head, 1 tail, 2 before, 3 after, 4 replace; default 0)
---@field args? table                  -- control name -> value
---@field to? SynthBusName|string      -- a ~sends destination; sets args.out (def must offer out: at its width)
---@field buffers? table
---@field mapped? table<string, true>  -- controls the caller maps after spawning (sc_lib.chain); not warned as unsent
--
--- The params table of spawnGroup (placement as for spawn).
---@class SynthGroupParams
---@field node_id? integer             -- use this ID instead of allocating one
---@field group? string|integer
---@field before? integer|string
---@field after? integer|string
---@field action? integer
--
--- The opts of sc_lib.order: exactly one of before / after / group.
---@class SynthOrderOpts
---@field before? integer|string       -- move to just before this node ID or persistent key
---@field after? integer|string        -- move to just after this node ID or persistent key
---@field group? string|integer        -- move into this group ("fx", "source", ...)
---@field tail? boolean                -- with `group`: the tail instead of the head
--
--- sc_lib.done: SuperCollider's Done actions by name; an unknown name throws.
---@class SynthDone
---@field none 0
---@field pauseSelf 1
---@field freeSelf 2
---@field freeSelfAndPrev 3
---@field freeSelfAndNext 4
---@field freeSelfAndFreeAllInPrev 5
---@field freeSelfAndFreeAllInNext 6
---@field freeSelfToHead 7
---@field freeSelfToTail 8
---@field freeSelfPausePrev 9
---@field freeSelfPauseNext 10
---@field freeSelfAndDeepFreePrev 11
---@field freeSelfAndDeepFreeNext 12
---@field freeAllInGroup 13
---@field freeGroup 14
---@field freeSelfResumeNext 15

--- A stage output in a sc_lib.patch() (lib/sc/patch.lua): pass it to a stage as
--- an inlet, give it to a control to map it, or combine it with `*` `+` `-` `/` `%` `^`.
---@class SynthSignal: SynthInlet
---@field name? string  the stage's name (nil for a sum)
---@operator mul(SynthSignal|number): SynthSignal
---@operator add(SynthSignal|number): SynthSignal
---@operator sub(SynthSignal|number): SynthSignal
---@operator div(SynthSignal|number): SynthSignal
---@operator mod(SynthSignal|number): SynthSignal
---@operator pow(SynthSignal|number): SynthSignal
---@operator unm: SynthSignal
local SynthSignal = {}

--- Cables to a `~sends` bus or to a stage of the same chain by name. Returns the signal.
---@param ... SynthTarget
---@return SynthSignal
function SynthSignal:to(...) end

--- A named output of the stage: `t:out("done")` is phraseDriver's `doneOut`.
---@param key string
---@return SynthSignal
function SynthSignal:out(key) end

--- Channel k (0-based) only, as one channel.
---@param k integer
---@return SynthSignal
function SynthSignal:ch(k) end

--- What a stage's inlet takes in a patch: any SynthSignal. A class of its own,
--- with no fields, so that a `{` typed where an inlet could also go completes
--- the def's controls and not SynthSignal's methods.
---@class SynthInlet

--- `p.<def>(...)` for every loaded SynthDef: generated into the project's
--- synth_types.lua by the SC boot (ServerFramework.writeSynthTypes), with each
--- def's controls and inlets. Empty until that file is (re)written.
---@class SynthPatchDefs

--- What sc_lib.patch() returns. `p.<def>([name], [inlet signals...], [args])`
--- adds a stage and returns its output.
---@class SynthPatch: SynthPatchDefs
local SynthPatch = {}

--- The stage list for `sc_lib.chain{ stages = ... }`; `p:stages(out, "mainPre")`
--- first cables `out` to "mainPre".
---@param sig? SynthSignal
---@param ... SynthTarget
---@return SynthStage[]
function SynthPatch:stages(sig, ...) end

--- The sum of a list of signals, `list[1] + list[2] + ...`: no stage, a cable from
--- each to whatever reads it. For a list built by a loop or lib.mapFn.
---@param list SynthSignal[]
---@return SynthSignal
function SynthPatch:sum(list) end

--- Prints what the patch compiled to, one line per stage in spawn order:
--- `name = def(inlets){ args }  -> targets`. `tostring(p)` gives the same text.
---@return SynthPatch
function SynthPatch:print() end
