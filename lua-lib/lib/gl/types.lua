---@meta
-- LuaLS annotations for the lib.gl patch, hand-written. The generated half (the
-- sources, GlArgs.<owner>, and the p.<name> calls in GlPatchDefs) is the
-- project's gl_types.lua, written by lua_core at boot.
-- Nothing requires this file at runtime.

--- An image: what a p. call returned. It has no fields, so `{` in a call
--- completes the settings.
---@class GlImage

--- An image that drawables are drawn into (p.target).
---@class GlTarget: GlImage

--- A mask: what lumakey, motion and mask_combine return.
---@class GlMask: GlImage

--- A drawable's `to`: a target, "screen", or a list of them.
---@alias GlTo GlTarget|"screen"|(GlTarget|"screen")[]

--- The calls of a patch by name, filled in by the generated file.
---@class GlPatchDefs

--- What gl.patch() returns.
---@class GlPatch: GlPatchDefs
local GlPatch = {}

--- A target: "_" then [a-z0-9_]+, at most 8 per patch. Listed in /gl/chain where it is made.
---@param name string
---@return GlTarget
function GlPatch.target(name) end

--- A new table for output:set: /gl/reset, /gl/chain and every setting written.
---@return table<OscAddress, any>
function GlPatch:settings() end

--- The same as text, one setting per line, /gl/chain first. Returns p.
---@return GlPatch
function GlPatch:print() end
