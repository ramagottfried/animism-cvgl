-- lib.sc.nodes: the node lifecycle -- spawn, spawn_persistent, set,
-- kill, release, order, spawnGroup, the `done` action names, and node() (a
-- persistent node from the boot script's ~nodes). Loaded through the lib.sc
-- facade; see lua-lib/lib/sc.lua.

local M = {}

-- Lua 5.1 / LuaJIT compatibility
local unpack = table.unpack or unpack

local sc_core = require("lib.sc.core")
local sc_args = require("lib.sc.args")
local sc_sends = require("lib.sc.sends")

local prefix = sc_core.prefix
local resolve_group = sc_core.resolve_group
local resolve_key = sc_core.resolve_key
local warn_unknown_key = sc_core.warn_unknown_key
local check_args = sc_args.check_args
local check_silent_defaults = sc_args.check_silent_defaults
local flatten_args = sc_args.flatten_args
local node_defs = sc_args.node_defs
local fade_nodes = sc_args.fade_nodes
local resolve_to = sc_sends.resolve_to

--- Resolves spawn/spawn_persistent's before=/after=/group= params into the
--- (add_action, target_id) pair /s_new takes. before=/after= win over group=
--- if both are given (warned, not an error -- easy to leave a stale group=
--- in place while adding before=). An unresolvable before=/after= key has no
--- safe fallback, so it fails the whole spawn rather than guessing a
--- placement -- same shape as resolve_args' buffers_ok.
--- @return integer|nil add_action, integer|nil target_id
--- @param fn_name string  calling function's name, used as the prefix of warnings
--- @param params SynthSpawnParams|SynthGroupParams
local function resolve_order(fn_name, params)
    if params.before ~= nil or params.after ~= nil then
        if params.group ~= nil then
            printc("yellow", "[sc.lua] " .. fn_name .. ": before=/after= and "
                .. "group= both given -- group= is ignored.")
        end
        if params.before ~= nil then
            return 2, resolve_key(fn_name, params.before)
        else
            return 3, resolve_key(fn_name, params.after)
        end
    end
    return params.action or 0, resolve_group(params.group)
end

--- One /n_setn per array-control value resolve_args set aside.
local function add_array_sets(output, node_id, arrays)
    if not arrays then return end
    for name, vals in pairs(arrays) do
        local msg = { prefix("/n_setn"), node_id, name, #vals }
        for _, x in ipairs(vals) do msg[#msg + 1] = x end
        output:add(unpack(msg))
    end
end

---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param params SynthSpawnParams
---@return integer|nil node_id  nil if the spawn was refused
function M.spawn(output, params)
    ---@type string
    local synth_name = params.def
    local misnamed = rawget(params, "name")   -- not a spawn key: read only to catch the typo
    if not synth_name then
        -- Falling back to "default" silently is how `name =` typos survive:
        -- the cue looks fine and the wrong synth plays. Say so instead.
        if misnamed then
            printc("red", "[sc.lua] spawn: use 'def', not 'name' -- got name='"
                .. tostring(misnamed) .. "'. Spawning it as the SynthDef.")
            synth_name = misnamed
        else
            printc("red", "[sc.lua] spawn: missing 'def' (SynthDef name); using \"default\"")
            synth_name = "default"
        end
    end

    -- `to`: a ~sends destination, resolved into args.out on a copy (the
    -- caller's table is theirs). Refused before anything is claimed.
    local args = params.args
    if params.to ~= nil then
        local ok, bus = resolve_to("spawn", synth_name, params.to, args)
        if not ok then return nil end
        args = {}
        for k, v in pairs(params.args or {}) do args[k] = v end
        args.out = bus
    end

    -- 1. Resolve where it lands. Before allocating anything: an
    -- unresolvable before=/after= target means there is nothing sane to
    -- allocate a node ID or a pool slot for.
    local add_action, target_id = resolve_order("spawn", params)
    if not target_id then return nil end

    -- 2. Get Node ID
    local node_id = params.node_id
    local we_allocated = false
    if not node_id then
        node_id = sc:nextID(synth_name)
        we_allocated = true
    end

    -- Node IDs are recycled. If this one used to belong to a persistent voice,
    -- drop the old association rather than letting it mislabel this synth.
    node_defs[node_id] = nil
    fade_nodes[node_id] = nil
    sc_args.chain_stages[node_id] = nil

    -- Buffer-valued args are pooled against this node, so they are released
    -- when it ends. On a fresh node every slot is newly claimed, so every
    -- bufnum lands in the /s_new args.
    local final_args, _, buffers_ok, arrays = sc_args.resolve_args(output, node_id, args, nil, synth_name)

    -- Don't spawn a synth we already know is broken. Without its buffers it
    -- would read bufnum 0 (silence) while still taking a node ID and a pool
    -- slot. The manager has already said why, once, so stay quiet here.
    --
    -- Hand back what was claimed on the way: resolve_args pools per arg, so a
    -- synth with three buffer args that fails on the third is still holding two
    -- slots for a node that will never exist and never send /n_end. Nothing
    -- else would reclaim these: IDs come back only on /n_end, and the full-pool
    -- sweep is a loud backstop, not a plan.
    if not buffers_ok then
        if we_allocated then sc:releaseNode(node_id) end
        return nil
    end

    -- After expansion, so this sees the real names (xBuf/yBuf,
    -- not val) -- which is the level scsynth actually checks against.
    check_args(synth_name, final_args)
    check_silent_defaults(synth_name, final_args, params.mapped)

    -- Support separate .buffers table for backward compatibility / explicit separation
    if params.buffers then
        for k, v in pairs(params.buffers) do
            local buf_id = sc_core.alloc_buffer(output, node_id, v)
            if buf_id then
                final_args[k] = buf_id
            end
        end
    end

    -- 4. Construct /s_new
    -- /s_new, name, id, action, target, [args...]
    ---@type any[]
    local s_new_msg = { prefix("/s_new"), synth_name, node_id, add_action, target_id }

    -- adding s_new synth args
    for k, v in pairs(final_args) do
        table.insert(s_new_msg, k)
        table.insert(s_new_msg, v)
    end
    
    output:add(unpack(s_new_msg))
    add_array_sets(output, node_id, arrays)

    return node_id
end

--- Spawns a persistent synth that survives cue reloads.
--- Uses persistentID(key) for name-based node tracking. 
-- @param output (userdata) The MapOSC bundle to write commands to.
-- @param params (table) Configuration:
--    - key (string): Unique identifier for this synth (e.g., "blob_3")
--    - def (string): SynthDef name (required)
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
--         (the def must offer `out:` at the destination's width).
-- @return node_id (int), is_new (bool)
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param params SynthSpawnParams
---@return integer|nil node_id
---@return boolean is_new
function M.spawn_persistent(output, params)
    local key = params.key
    local synth_def = params.def
    
    if not key then
        printc("red", "[sc.lua] Error: spawn_persistent requires 'key'")
        return nil, false
    end
    
    if not synth_def then
        printc("red", "[sc.lua] Error: spawn_persistent requires 'def' (SynthDef name)")
        return nil, false
    end

    local args = params.args
    if params.to ~= nil then
        local ok, bus = resolve_to("spawn_persistent", synth_def, params.to, args)
        if not ok then return nil, false end
        args = {}
        for k, v in pairs(params.args or {}) do args[k] = v end
        args.out = bus
    end

    -- Resolve where it lands before reserving the key: an unresolvable
    -- before=/after= target means there is nothing sane to reserve it for.
    local add_action, target_id = resolve_order("spawn_persistent", params)
    if not target_id then return nil, false end

    -- Get or create persistent ID (survives reload)
    local node_id, is_new = sc:persistentID(key, true)
    
    if not is_new then
        -- Already exists - just update it
        M.set(output, node_id, params.args)
        printc("red", "[sc.lua] M.spawn_persistent error, synth already exists: " .. key .. " (ID: " .. node_id .. ")")
        -- printc("blue", "[sc.lua] spawn_persistent: updating existing node " .. key .. " (" .. node_id .. ")")
        return node_id, false
    end
    
    -- New node - spawn it
    local final_args, _, buffers_ok, arrays = sc_args.resolve_args(output, node_id, args, nil, synth_def)

    -- Same as spawn, plus: persistentID(key, true) has already reserved the
    -- key, so release it. Otherwise the next call believes the synth exists
    -- and quietly downgrades to set against a node that was never
    -- created.
    --
    -- releaseNode matters more here than in spawn: a persistent node that never
    -- exists never sends /n_end, so nothing would reclaim its ID or its pool slots.
    if not buffers_ok then
        sc:releaseNode(node_id)
        sc:clearPersistentID(key)
        return nil, false
    end

    check_args(synth_def, final_args)

    -- No check_unset here, deliberately. "Spawn bare, then drive it with
    -- set" is the whole point of a persistent voice, so an unset
    -- phrase param is normal on this path and warning about it would train you
    -- to ignore the warning on the transient path, where it is always right.
    -- Use `M.describe` when a persistent voice is the silent one.

    -- Remembered so set, which only ever sees a key or a node ID,
    -- can be checked against the same SynthDef.
    node_defs[node_id] = synth_def

    ---@type any[]
    local s_new_msg = { prefix("/s_new"), synth_def, node_id, add_action, target_id }
    for k, v in pairs(final_args) do
        table.insert(s_new_msg, k)
        table.insert(s_new_msg, v)
    end
    output:add(unpack(s_new_msg))
    add_array_sets(output, node_id, arrays)
    return node_id, true
end

--- Sets control parameters on a running node: `set(output, "voice1", { freq = 440 })`
--- by persistent key (a string), `set(output, 2000, { ... })` by node ID (a number).
--- A keyed chain's key names its group, so the /n_set reaches every node in it
--- (`set(output, key, { gate = 0 })` ends a chain's gated envelope).
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param key_or_id string|integer  persistent key, or node ID
---@param args? table  control name -> value
---@return integer|nil node_id
function M.set(output, key_or_id, args)
    local node_id, key
    if type(key_or_id) == "number" then
        node_id = key_or_id
    elseif type(key_or_id) == "string" then
        key = key_or_id
        node_id = sc:persistentID(key, false)
    end

    if not node_id or node_id < 0 then
        warn_unknown_key("set", key, node_id)
        return
    end

    -- Same choke point as spawn. Buffer args reuse the slot this node already
    -- owns, so a per-frame update is one /b_setn with no new slot -- the synth
    -- is already pointing at the right bufnum. A Phrase rewritten that way
    -- does add `t_reload = 1` to the /n_set, so PhraseLookup re-reads the
    -- table's length (see resolve_args); a plain buffer arg sends no /n_set.
    -- The def is not passed in, but spawn_persistent recorded it against this
    -- node ID. Absent (a hand-supplied node_id like the static reverb, or after
    -- a module reload) simply means no check, not a warning -- and a table arg
    -- is then a buffer, since array controls cannot be told apart.
    local def = node_defs[node_id]
    local set_args, has_args, _, arrays = sc_args.resolve_args(output, node_id, args, nil, def)
    if def then check_args(def, set_args) end

    if has_args then
        ---@type any[]
        local set_msg = { prefix("/n_set"), node_id }
        for k, v in pairs(set_args) do
            table.insert(set_msg, k)
            table.insert(set_msg, v)
        end
        output:add(unpack(set_msg))
    end
    add_array_sets(output, node_id, arrays)

    return node_id
end

--- Terminates a synth immediately (n_free).
-- @param output (userdata) MapOSC bundle
-- @param id (int or string) Node ID or persistent key name
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param id integer|string  node ID or persistent key
function M.kill(output, id)
    if not id then
        printc("red", "[sc.lua] Error: M.kill requires 'id'")
        return
    end

    local node_id = resolve_key("kill", id)
    if not node_id then return end
    if type(id) == "string" then
        -- Clean up client-side persistence immediately
        sc:clearPersistentID(id)
    end
    node_defs[node_id] = nil
    fade_nodes[node_id] = nil
    sc_args.chain_stages[node_id] = nil
    output:add(prefix("/n_free"), node_id)
end

--- Releases a node: the framework ending for a chain made with `fade`.
-- Sends ONE /n_set per linkFade node of that chain, addressed to the node ids
-- (never the group): `fadeTime t fadeCurve c fadeGate 0` (each only when given). The
-- linkFade fades, then its doneAction 14 frees the group. Fade time: this `t`,
-- else the last set(..., { fadeTime = x }), else the chain's `fade`, else 0 (a cut).
-- Curve likewise: this `curve`, else set(..., { fadeCurve = c }), else -4 (Env curve).
-- release never sends `gate`; that is the user's, via set(output, key, { gate = 0 }).
-- No linkFade recorded for the id (`fade = false`, an unkeyed chain without
-- fade, a spawn_persistent synth, unknown): kill.
-- @param output (userdata) MapOSC bundle
-- @param id (int or string) Node ID or persistent key name
-- @param fadeTime (float, optional) Fade time in seconds
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param id integer|string  node ID or persistent key
---@param fadeTime? number  seconds; overrides the preset fadeTime
---@param curve? number  Env curve of the fade (default -4); overrides the preset fadeCurve
function M.release(output, id, fadeTime, curve)
    if not id then return end
    local node_id = id
    if type(id) == "string" then
        node_id = sc:persistentID(id, false)
    end
    local fades = node_id and fade_nodes[node_id]
    if not fades then
        M.kill(output, id)
        return
    end
    for _, fid in ipairs(fades) do
        ---@type any[]
        local msg = {prefix("/n_set"), fid}
        if fadeTime then
            table.insert(msg, "fadeTime")
            table.insert(msg, fadeTime)
        end
        if curve then
            table.insert(msg, "fadeCurve")
            table.insert(msg, curve)
        end
        table.insert(msg, "fadeGate")
        table.insert(msg, 0)
        output:add(unpack(msg))
    end
    -- The key is free the moment the fade starts, as with kill: the fading
    -- group finishes under its node ID (its /n_end reclaims that ID and, by ID
    -- match, never the key's next owner), so a cue reload -- close() then init()
    -- in one frame -- rebuilds the same key straight away and the two crossfade.
    if type(id) == "string" then
        sc:clearPersistentID(id)
    end
end

--- Repositions an already-running node (/n_order). Complements
--- before=/after=/group= on spawn/spawn_persistent, which only place a node
--- at creation -- this moves one that is already playing, with no rebuild
--- and no gap in sound.
-- @param output (userdata) MapOSC bundle
-- @param id (int or string) Node ID or persistent key of the node to move.
-- @param opts (table) exactly one of:
--    - before (int|string): move to just before this node ID or persistent key
--    - after  (int|string): move to just after this node ID or persistent key
--    - group  (string|int): move into this group ("fx", "source", ...) -- the
--         HEAD of it by default, or the TAIL if `tail = true` is also given
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param id integer|string  node ID or persistent key
---@param opts SynthOrderOpts
function M.order(output, id, opts)
    opts = opts or {}
    local node_id = resolve_key("order", id)
    if not node_id then return end

    local add_action, target_id
    if opts.before ~= nil then
        add_action, target_id = 2, resolve_key("order", opts.before)
    elseif opts.after ~= nil then
        add_action, target_id = 3, resolve_key("order", opts.after)
    elseif opts.group ~= nil then
        add_action, target_id = opts.tail and 1 or 0, resolve_group(opts.group)
    else
        printc("red", "[sc.lua] order: needs one of before=, after=, or group=")
        return
    end
    if not target_id then return end

    output:add(prefix("/n_order"), add_action, target_id, node_id)
end

--- SuperCollider's `Done` actions by name, mirroring the class of the same name
--- (Done.schelp) so a cue and a SynthDef read alike.
---
--- These are not numbers to guess at, and the one a chain needs sits between two
--- that look right and are not:
---
---   freeGroup       14  frees the enclosing group and everything in it. This is
---                       what ends a chain, and the only one that does so
---                       wherever in the group the ending stage happens to sit.
---   freeAllInGroup  13  frees the SIBLINGS and leaves the group standing, so
---                       every chain would leak a group and a bus slot.
---   freeSelfToHead   7  reaches only the nodes BEFORE it, so a terminal stage
---                       using it would spare everything downstream.
---
--- Measured in tests/sc/test_chain.scd section 4.
---
--- An unknown name THROWS rather than returning nil, because nil is the one
--- wrong answer that stays quiet: `doneAction = nil` drops the argument, the
--- synth keeps its own default of 2, and the chain simply never ends.
---@type SynthDone
M.done = setmetatable({
    none                     = 0,
    pauseSelf                = 1,
    freeSelf                 = 2,
    freeSelfAndPrev          = 3,
    freeSelfAndNext          = 4,
    freeSelfAndFreeAllInPrev = 5,
    freeSelfAndFreeAllInNext = 6,
    freeSelfToHead           = 7,
    freeSelfToTail           = 8,
    freeSelfPausePrev        = 9,
    freeSelfPauseNext        = 10,
    freeSelfAndDeepFreePrev  = 11,
    freeSelfAndDeepFreeNext  = 12,
    freeAllInGroup           = 13,
    freeGroup                = 14,
    freeSelfResumeNext       = 15,
}, {
    __index = function(_, key)
        error("[sc.lua] sc_lib.done has no '" .. tostring(key)
            .. "'. The names mirror SuperCollider's Done class: freeSelf (2, "
            .. "the default), freeGroup (14, ends a chain), none, pauseSelf, "
            .. "freeAllInGroup, freeSelfToHead, ... -- see Done.schelp.", 2)
    end,
})

--- Creates an empty group (/g_new).
---
--- A group's ID is reclaimed only on its /n_end, like any node's: a stage's
--- doneAction 14 or an explicit free. There is no timeout reclaim; if the ID
--- pool fills, the manager's full-pool sweep queries scsynth's node tree and
--- loudly reclaims IDs the server confirms are gone. A group that nothing frees
--- leaks until the app quits, exactly as a spawn_persistent voice does:
--- `sc_lib.kill(output, group_id)` is the answer, and freeing a group frees
--- every node inside it.
-- @param output (userdata) MapOSC bundle
-- @param params (table) group/before/after/action, same as spawn, plus:
--    - node_id (int, optional): use this ID instead of allocating one
-- @return group_id (int) or nil if before=/after= could not be resolved
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param params? SynthGroupParams
---@return integer|nil group_id  nil if before=/after= could not be resolved
function M.spawnGroup(output, params)
    params = params or {}
    local add_action, target_id = resolve_order("spawnGroup", params)
    if not target_id then return nil end

    local group_id = params.node_id or sc:nextID("group")
    sc_args.fade_nodes[group_id] = nil   -- recycled ID
    sc_args.chain_stages[group_id] = nil
    output:add(prefix("/g_new"), group_id, add_action, target_id)
    return group_id
end

--- A persistent node declared in the boot script's `~nodes`, by name:
--- `sc_lib.node("convBFormat").id`. Also carries `def` and `reads`.
---
--- Throws on an unknown name, listing the known ones -- same guard as the boot
--- script's `~speakerArray`/`~sendNamed`, and for the same reason: a nil `.id` here
--- surfaces much later as a /n_set that silently reaches nothing.
---@param name string  a `~nodes` name
---@return SynthSendMapNode
function M.node(name)
    local map = sc_sends.load_send_map()
    if not map then
        error("[sc.lua] node('" .. tostring(name) .. "'): no sc_send_map.lua -- "
            .. "boot the SC server to generate it.", 2)
    end

    local n = (map.nodes or {})[name]
    if not n then
        local known = {}
        for k in pairs(map.nodes or {}) do known[#known + 1] = k end
        table.sort(known)
        error("[sc.lua] no persistent node called '" .. tostring(name)
            .. "'. Known: " .. table.concat(known, ", "), 2)
    end
    return n
end

return M
