---@meta
-- LuaLS annotations for the lib.sc stage and spawn API, hand-written. The
-- generated half (SynthDefName, SynthBusName, SynthNodeName, SynthArgs.<def>,
-- SynthDefs) is proj/<name>/synth_types.lua, written by the SC boot.
-- Nothing requires this file at runtime.

---@alias SynthTarget SynthBusName|SynthNodeName|string  -- `|string` keeps "stage.control", "stage.in2" and "k->name" legal

--- One entry of a chain's `stages` list (see lib/sc/chain.lua).
---@class SynthStage
---@field name? string                 -- lets other stages say `to = "name"`, and indexes the returned ids
---@field def SynthDefName
---@field to? SynthTarget|SynthTarget[]
---@field args? table                  -- the def's controls; d.<def>(args) types them per def

--- A stage minus its def and args: the second parameter of d.<def>(args, opts).
---@class SynthStageOpts
---@field name? string
---@field to? SynthTarget|SynthTarget[]

--- A named summing point inside a chain: `{ bus = "harm", to = "vocoder.in2" }`.
---@class SynthChainBus
---@field bus string
---@field to? SynthTarget|SynthTarget[]

---@class SynthChainCfg
---@field key? string
---@field stages (SynthStage|SynthChainBus)[]
---@field group? string|integer
---@field before? integer|string
---@field after? integer|string
---@field action? integer

--- The params table of spawn / spawn_persistent / spawnGroup (see lib/sc/nodes.lua).
---@class SynthSpawnParams
---@field def SynthDefName
---@field key? string                  -- spawn_persistent only
---@field node_id? integer
---@field group? string|integer
---@field before? integer|string
---@field after? integer|string
---@field action? integer
---@field args? table
---@field to? SynthBusName|string
---@field buffers? table
