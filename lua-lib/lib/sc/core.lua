-- lib.sc.core: the pieces every other lib.sc submodule leans on -- the ordered
-- OSC address prefix (and the message counter behind it), group and persistent-key
-- resolution with their warn-once state, and the buffer helpers (pad_to,
-- set_buffer, alloc_buffer). Loaded through the lib.sc facade; see lua-lib/lib/sc.lua.

--- A buffer to allocate: samples, channel arrays (interleaved for you), or the wrapped form.
---@alias SynthBufferDef number[]|number[][]|{ data: number[]|number[][], channels?: integer }
local M = {}

-- Lua 5.1 / LuaJIT compatibility
local unpack = table.unpack or unpack

-- Internal counter to ensure correct ordering and unique keys in MapOSC
M.message_counter = 0

-- Helper to prefix OSC addresses with a strictly ordered sequence number.
-- Format: /sc/<00000>/<suffix>
-- This guarantees that MapOSC sorts them in the order they were created.
---@param addr string  address suffix; the result is `/sc/<counter>/<addr>`
---@return string  "/sc/<00000>/<addr>"
local function prefix(addr)
    M.message_counter = M.message_counter + 1
    if M.message_counter > 99999 then M.message_counter = 0 end
    
    -- Ensure suffix starts with /
    local suffix = addr
    if string.sub(suffix, 1, 1) ~= "/" then suffix = "/" .. suffix end
    
    return string.format("/sc/%05d%s", M.message_counter, suffix)
end
M.prefix = prefix


-- Node ID of the group dynamic voices are spawned into.
--
-- NOT group 1: that one also holds the SC boot script's persistent synths
-- (reverb, delay), and the app clears its voice group at startup, which would
-- take them with it. The C++ side owns the number (config.json osc.voice_group)
-- so both ends cannot drift apart.
local warned_no_voice_group = false
local function voice_group()
    if sc and sc.voiceGroup then return sc:voiceGroup() end
    if not warned_no_voice_group then
        warned_no_voice_group = true
        printc("red", "[sc.lua] sc:voiceGroup() unavailable -- falling back to group 1. "
            .. "Voices will be spawned alongside the persistent fx synths.")
    end
    return 1
end

--- Resolves spawn/spawn_persistent/order's `group` param to a group ID.
--- A raw number passes through unchanged; a name ("fx", "source", "decode",
--- ...) is looked up against the boot script's `~groups` via sc:groupID(),
--- filled from the /sc/groups message on every SC boot; nil means the voice
--- group. An unknown name warns once and falls back to the voice group --
--- always a safe, sounding choice, unlike an unresolvable before=/after=
--- target, which has no safe default (see resolve_key).
local warned_groups = {}
---@param name number|string|nil  group ID, a `~groups` name, or nil for the voice group
---@return integer
local function resolve_group(name)
    if name == nil then return voice_group() end
    if type(name) == "number" then return name end

    local id = (sc and sc.groupID) and sc:groupID(name) or nil
    if id and id >= 0 then return id end

    if not warned_groups[name] then
        warned_groups[name] = true
        printc("red", "[sc.lua] unknown group '" .. tostring(name)
            .. "' -- falling back to the voice group. Group names come from "
            .. "~groups in the boot script (proj/sc-dev/start_sc_server.scd); "
            .. "check for a typo, or that the server has finished booting.")
    end
    return voice_group()
end
M.resolve_group = resolve_group

-- Reports a persistent key that has no node behind it.
--
-- Once per key, not once per call: the caller is usually inside a per-contour
-- loop running at frame rate, so an unthrottled print buries everything else in
-- the terminal. The key itself is the diagnostic -- the old message printed only
-- the resolved id (always -1) and left you unable to tell which voice it was.
local warned_keys = {}
local warned_key_count = 0
local function warn_unknown_key(fn, key, node_id)
    local label = tostring(key or node_id)
    if warned_keys[label] then return end
    if warned_key_count > 256 then
        warned_keys = {}
        warned_key_count = 0
    end
    warned_keys[label] = true
    warned_key_count = warned_key_count + 1

    printc("red", "[sc.lua] " .. fn .. ": no synth for key '" .. label
        .. "'. Either its spawn_persistent never ran (a cue that takes over "
        .. "mid-gesture never saw the note-on), or the spawn was skipped "
        .. "because the buffer pool could not serve it.")
end
M.warn_unknown_key = warn_unknown_key

--- Resolves a node ID or persistent key to a node ID, or nil (already
--- warned via warn_unknown_key) if a string key has no node behind it.
--- Shared by kill, order, and spawn/spawn_persistent's before=/after=.
---@param fn_name string  caller's name, for the warning
---@param id integer|string|nil  node ID (passed through) or persistent key
---@return integer|nil
local function resolve_key(fn_name, id)
    if type(id) ~= "string" then return id end
    local node_id = sc:persistentID(id, false)
    if not node_id or node_id < 0 then
        warn_unknown_key(fn_name, id, node_id)
        return nil
    end
    return node_id
end
M.resolve_key = resolve_key

-- Helper to check if a table is an array of tables (multichannel)
local function is_multichannel(t)
    return type(t) == "table" and #t > 0 and type(t[1]) == "table"
end

-- Helper to pad a table to a specific length with zeros
---@param t number[]
---@param len integer  length to pad to, with zeros
---@return number[]
function M.pad_to(t, len)
    local padded = {}
    for i = 1, len do
        padded[i] = t[i] or 0.0
    end
    return padded
end

-- Helper to interleave channels
local function interleave(source)
    local num_ch = #source
    local len = 0
    -- Find max length to be safe, or assume equal? Let's assume first defines length
    if num_ch > 0 then len = #(source[1]) end
    
    local mixed = {}
    for i = 1, len do
        for c = 1, num_ch do
            table.insert(mixed, source[c][i] or 0)
        end
    end
    return mixed, num_ch
end


--- Writes `data` into an existing buffer from frame 0 (/b_setn). Allocates
--- nothing: `buf_id` must already exist -- get one from alloc_buffer, or from
--- sc:poolBufferFor for pooled control data.
---@param output cvgl.MapOSC  the bundle the /b_setn message is added to
---@param buf_id integer  an already-allocated buffer number
---@param data number[]  flat samples written from frame 0; a multichannel buffer wants them already interleaved (alloc_buffer does that for you)
function M.set_buffer(output, buf_id, data)
    -- /b_setn: bufNum, startFrame, count, val1...
    ---@type any[]
    local set_msg = {prefix("/b_setn"), buf_id, 0, #data}
    -- Append data
    for _, val in ipairs(data) do
        table.insert(set_msg, val)
    end
    output:add(unpack(set_msg))
end

--- Allocates a buffer owned by `node_id` (freed with it) and fills it from
--- `buf_def`: a data array, `{ data = {...}, channels = 1 }`, or an array of
--- per-channel arrays `{ {ch1...}, {ch2...} }`, which is interleaved.
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param node_id integer  owner node, for auto-cleanup
---@param buf_def SynthBufferDef
---@param skip_set? boolean  allocate only; the caller sends /b_setn
---@return integer? buf_id  -1 if allocation failed, nil if the definition is empty
---@return number[]? data
function M.alloc_buffer(output, node_id, buf_def, skip_set)
    local data = nil
    local channels = 1

    -- Case 1: Extended definition {data=..., channels=...}
    if type(buf_def) == "table" and buf_def.data then
        if is_multichannel(buf_def.data) then
            data, channels = interleave(buf_def.data)
        else
            data = buf_def.data
            channels = buf_def.channels or 1
        end

    -- Case 2: Implicit definition (Array or Array-of-Arrays)
    elseif type(buf_def) == "table" then
        if is_multichannel(buf_def) then
            data, channels = interleave(buf_def)
        else
            data = buf_def
            channels = 1
        end
    end

    if type(data) ~= "table" or #data == 0 then
        printc("yellow", "[sc.lua] Warning: Buffer definition is empty or invalid.")
        return nil
    end

    -- Alloc buffer linked to this node
    local buf_id = sc:allocBuffer(node_id)
    if buf_id > 0 then
        -- /b_alloc: bufNum, numFrames, numChannels
        local num_frames = math.floor(#data / channels)
        output:add(prefix("/b_alloc"), buf_id, num_frames, channels)

        -- If not skipping set, send b_setn immediately (Warning: Intra-bundle race potential!)
        if not skip_set then
            M.set_buffer(output, buf_id, data)
        end
        
        -- Return data for manual setting if needed
        return buf_id, data
    else
        printc("red", "[sc.lua] Error allocating buffer")
        return -1, nil
    end
end

--- Every sample buffer number, in the app's index order (feeds a lookupTable `tableBuf`).
---@return integer[]
function M.sampleIds()
    local n = sc:getSampleBufferCount()
    if n > 128 then
        printc("red", "[sc.lua] sampleIds: " .. n .. " samples, a pooled buffer holds 128 -- truncating")
        n = 128
    end
    local ids = {}
    for i = 0, n - 1 do ids[#ids + 1] = sc:getSampleBufferIdByIndex(i) end
    return ids
end

return M
