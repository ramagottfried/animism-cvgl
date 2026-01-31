local M = {}

-- Lua 5.1 / LuaJIT compatibility
local unpack = table.unpack or unpack

-- Helper to safely unpack large tables is usually needed, but for control data
-- standard unpack is usually sufficient (limit ~8000 items).

--- Spawns a SuperCollider synth with automatic buffer allocation.
--- Use this for control-rate buffers (envelopes, sequences) attached to a synth.
-- @param output (userdata) The MapOSC bundle to write commands to.
-- @param params (table) Configuration:
--    - name (string): SynthDef name
--    - node_id (int, optional): Explicit node ID (defaults to auto-generated)
--    - duration (int, optional): Expected duration in ms for Janitor (defaults to 1000)
--    - group_id (int, optional): Target Group ID (defaults to 1)
--    - action (int, optional): Add Action (0=head, 1=tail, etc. defaults to 0)
--    - args (table, optional): Synth control arguments { freq=440, amp=0.5 }
--    - buffers (table, optional): Buffers to allocate and set.
--         Key = Synth argument name for the buffer number.
--         Value = Array of floats OR { data={...}, channels=1 }


-- Internal counter to ensure correct ordering and unique keys in MapOSC
M.message_counter = 0

-- Helper to prefix OSC addresses with a strictly ordered sequence number.
-- Format: /sc/<00000>/<suffix>
-- This guarantees that MapOSC sorts them in the order they were created.
local function prefix(addr)
    M.message_counter = M.message_counter + 1
    if M.message_counter > 99999 then M.message_counter = 0 end
    
    -- Ensure suffix starts with /
    local suffix = addr
    if string.sub(suffix, 1, 1) ~= "/" then suffix = "/" .. suffix end
    
    return string.format("/sc/%05d%s", M.message_counter, suffix)
end


-- Helper to check if a table is an array of tables (multichannel)
local function is_multichannel(t)
    return type(t) == "table" and #t > 0 and type(t[1]) == "table"
end

-- Helper to pad a table to a specific length with zeros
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


--- Allocates and populates a buffer linked to a specific node ID.
-- @param output (userdata) The MapOSC bundle.
-- @param node_id (int) The owner node ID (for auto-cleanup).
-- @param buf_def (table|array) Data array OR {data={}, channels=1}.
--        Supports {{ch1...}, {ch2...}} for automatic interleaving.
-- @return buf_id (int) The allocated buffer number, or nil if failed.
-- Public set buffer function
function M.set_buffer(output, buf_id, data)
    -- /b_setn: bufNum, startFrame, count, val1...
    local set_msg = {prefix("/b_setn"), buf_id, 0, #data}
    -- Append data
    for _, val in ipairs(data) do
        table.insert(set_msg, val)
    end
    output:add(unpack(set_msg))
end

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
        print("[sc.lua] Warning: Buffer definition is empty or invalid.")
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
        print("[sc.lua] Error allocating buffer")
        return -1, nil
    end
end

-- Buffer Pool Configuration
local pool_start = 512 
local pool_end = 1024 -- Exclusive upper bound (1024 -> IDs 512..1023)

-- Configure the ID range for the automation pool (buffers must be pre-allocated on Server!)
function M.configure_pool(start_id, count)
    pool_start = start_id
    pool_end = start_id + count
    print("[sc.lua] Buffer Pool Configured: IDs " .. pool_start .. " to " .. (pool_end - 1))
end

-- Get next buffer from pool and fill it
function M.get_pool_buffer(output, data)
    -- Use C++ ring counter "buf_pool" with absolute range [start, end)
    local buf_id = math.floor(sc:nextRingID("buf_pool", pool_start, pool_end))
    M.set_buffer(output, buf_id, data)
    return buf_id
end

-- Helper to process arguments and buffer pools (Shared logic)
-- Helper to process arguments and buffer pools (Shared logic)
function M.process_args(osc_bundle, args, target_map)
    if not args then return false end
    
    local has_args = false
    for k, v in pairs(args) do
        if type(v) == "table" then
            -- Use Buffer Pool for inline tables to avoid async allocation race
            local buf_id = M.get_pool_buffer(osc_bundle, v)
            if buf_id then
                target_map[k] = buf_id
                has_args = true
            else
                print("[sc.lua] Failed to get pool buffer for arg: " .. k)
            end
        else
            -- Simple Number or String
            target_map[k] = v
            has_args = true
        end
    end
    return has_args
end

function M.spawn(output, params)
    local synth_name = params.name or "default"
    
    -- 1. Duration Logic (Janitor needs ms)
    local janitor_duration = params.duration
    if not janitor_duration then
        if params.args and params.args.dur then
            -- Fallback: Use synth 'dur' arg (seconds) -> ms
            janitor_duration = params.args.dur * 1000
        else
            janitor_duration = 1000 -- Default
        end
    end

    -- 2. Get Node ID
    local node_id = params.node_id
    if not node_id then
        node_id = sc:nextID(synth_name, janitor_duration)
    end

    local final_args = {}
    
    -- Use shared helper to populate final_args map
    -- We pass final_args as the "output" map for this mode
    M.process_args(output, params.args, final_args)
        
    -- Support separate .buffers table for backward compatibility / explicit separation
    if params.buffers then
        for k, v in pairs(params.buffers) do
            local buf_id = M.alloc_buffer(output, node_id, v)
            if buf_id then
                final_args[k] = buf_id
            end
        end
    end

    -- 3. Construct /s_new
    -- /s_new, name, id, action, target, [args...]
    local s_new_msg = { prefix("/s_new"), synth_name, node_id, params.action or 0, params.group_id or 1 }
    
    -- adding s_new synth args
    for k, v in pairs(final_args) do
        table.insert(s_new_msg, k)
        table.insert(s_new_msg, v)
    end
    
    output:add(unpack(s_new_msg))

    return node_id
end

--- Sets control parameters for a persistent node.
-- Can use explicit node_id or resolve by name (if C++ mapping exists).
-- @param output (userdata) MapOSC bundle
-- @param params (table) { name="synthName", node_id=2000, args={...} }
function M.set_persistent(output, params)
    local node_id = params.node_id
    print(node_id)
    printc("cyan", "set persistent node id " .. tostring(node_id))
    -- If no explicit ID, try to resolve by name
    if not node_id and params.name then
        -- Returns id, is_new
        printc("cyan", "node not found")
        node_id = sc:persistentID(params.name)
    end

    if not node_id then 
        print("[sc.lua] Error: M.set_persistent requires 'node_id' or 'name'")
        return 
    end

    local set_msg = { prefix("/n_set"), node_id }
    local has_args = false

    if params.args then
        for k, v in pairs(params.args) do
            if type(v) == "table" then
                -- Pool Buffer
                local buf_id = M.get_pool_buffer(output, v)
                if buf_id then
                    table.insert(set_msg, k)
                    table.insert(set_msg, buf_id)
                    has_args = true
                end
            else
                table.insert(set_msg, k)
                table.insert(set_msg, v)
                has_args = true
            end
        end
    end

    if has_args then
        output:add(unpack(set_msg))
    end
    
    return node_id
end

--- Terminates a synth immediately (n_free).
-- @param output (userdata) MapOSC bundle
-- @param node_id (int) Node ID to free
function M.kill(output, node_id)
    if not node_id then return end
    output:add(prefix("/n_free"), node_id)
end

--- Releases a synth (sets gate=0).
-- Requires the synth to have a 'gate' argument.
-- @param output (userdata) MapOSC bundle
-- @param node_id (int) Node ID to release
-- @param fadeTime (float, optional) Fade time in seconds (if synth has fadeTime arg)
function M.release(output, node_id, fadeTime)
    if not node_id then return end
    local msg = {prefix("/n_set"), node_id, "gate", 0}
    if fadeTime then
        table.insert(msg, "fadeTime")
        table.insert(msg, fadeTime)
    end
    output:add(unpack(msg))
end

--[[
    USAGE EXAMPLES
    --------------

    local sc = require("lib.sc")

    -- 1. Simple spawn with explicit buffers
    sc.spawn(output, {
        name = "mySynth",
        duration = 1000,
        args = { freq = 440, amp = 0.5 },
        buffers = { 
            envBuf = {0, 1, 0}  -- Allocates single-channel buffer
        }
    })

    -- 2. Unified args (Buffers inline)
    sc.spawn(output, {
        name = "phasorSynth",
        args = {
            freq = 440,
            -- Buffer defined inline (auto-detected by table type)
            freqTable = {200, 400, 800, 200}, 
            -- Explicit multichannel buffer (2 channels)
            stereoTable = { {1, 2}, {3, 4} } 
        }
    })
]]

return M
