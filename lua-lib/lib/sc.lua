local M = {}

local lib_vector = require("lib.vector")

-- Lua 5.1 / LuaJIT compatibility
local unpack = table.unpack or unpack

-- Helper to safely unpack large tables is usually needed, but for control data
-- standard unpack is usually sufficient (limit ~8000 items).

--- Spawns a SuperCollider synth with automatic buffer allocation.
--- Use this for control-rate buffers (envelopes, sequences) attached to a synth.
-- @param output (userdata) The MapOSC bundle to write commands to.
-- @param params (table) Configuration:
--    - def (string): SynthDef name. NOTE: the key is `def`, not `name`.
--    - node_id (int, optional): Explicit node ID (defaults to auto-generated)
--    - duration (int, optional): Expected duration in ms for Janitor (defaults to 1000)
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
--- ...) is looked up against the boot script's ~groups via sc:groupID(),
--- filled from the /sc/groups message on every SC boot; nil means the voice
--- group. An unknown name warns once and falls back to the voice group --
--- always a safe, sounding choice, unlike an unresolvable before=/after=
--- target, which has no safe default (see resolve_key).
local warned_groups = {}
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

--- Resolves a node ID or persistent key to a node ID, or nil (already
--- warned via warn_unknown_key) if a string key has no node behind it.
--- Shared by kill, order, and spawn/spawn_persistent's before=/after=.
local function resolve_key(fn_name, id)
    if type(id) ~= "string" then return id end
    local node_id = sc:persistentID(id, false)
    if not node_id or node_id < 0 then
        warn_unknown_key(fn_name, id, node_id)
        return nil
    end
    return node_id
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

-- ===========================================================================
-- Param: offset + scale x an optional breakpoint envelope
--
-- PhraseLib reads a phrase param as offset/scale plus, when scale wants one, a
-- pair of buffers -- x (phase) and y (value) -- via PhraseLookup.ar(phase,
-- xBuf, yBuf, ...). Two things about that pairing are easy to get wrong by
-- hand, so `Param` makes them structural rather than remembered:
--
--   1. PhraseLookup reads the table's length off its CONTENTS: the table ends
--      at the first strict decrease in x (equal x is a step). A pool slot is
--      128 frames and /b_setn only writes #data of them, so past the data the
--      slot holds whatever it held before -- on a recycled slot the previous
--      occupant's x, which can continue non-decreasingly from the new table's
--      last point and would then be played as part of it. `Param` appends one
--      x frame below every real point (X_END) after the data, so the table
--      always ends where the data does. Measured in the SC repo's
--      ugens/source/PhraseLookup/PhraseLookup_verify.scd, case 9b.
--
--   2. x and y must reach the server in the SAME bundle, or a swap can be read
--      as new-x-against-old-y for a control block, which is a wrong lookup
--      rather than a blend. Measured in tests/sc/test_xy_bundle_atomicity.scd
--      (0 mismatches bundled, 120 unbundled). Expanding a pair together keeps
--      both writes in one tick's bundle.
--
-- An envelope's x/y stay plain arrays carrying lib.vector's metatable, so all
-- the elementwise manipulation you'd want is already available:
--
--     local p = sc_lib.param(percEnvs.amp[0])
--     p.env.y = p.env.y * 0.8
--     p.env.y = vec.clip(p.env.y, 0, 1)
--
-- Anything richer than elementwise belongs in lib.Sequencer, not here.
-- See docs/phrase-param-design.md for the full constructor-shape spec.
-- ===========================================================================

-- The end-of-table mark PhraseLookup reads: one x frame strictly below the
-- point before it. x is a phase and never negative (Param:expand rejects a
-- negative first point), so -1 is below every real point.
local X_END = -1

local Param = {}
Param.__index = Param

--- True if `v` is a Param built by M.param.
function M.is_param(v)
    return type(v) == "table" and getmetatable(v) == Param
end

--- Builds a Param from any of:
---   M.param(1000)                              -- constant: {offset=1000, scale=0}
---   M.param{ offset = 0, scale = 1 }            -- plain offset/scale/interp
---   M.param{ x = {0, 0.5, 1}, y = {0, 1, 0} }    -- envelope, parallel arrays
---   M.param{ time = {...}, val = {...} }         -- envelope, aliases for x/y
---   M.param{ {0, 0}, {0.5, 1}, {1, 0} }          -- envelope, {phase,value} pairs
---   M.param(existingParam)                       -- passthrough
--- An envelope shape defaults offset to 0 and scale to 1 (modulation around a
--- base), overridable by giving offset/scale alongside x/y in the same table.
--- @param spec number|table
--- @param opts table|nil { time_key = "envX", val_key = "envY" } for synths
---        that do not follow the <name>_xBuf / <name>_yBuf convention;
---        { interp = 0|1|boolean } to set PhraseLib's stepped/linear flag
---        when `spec` itself carries none (e.g. a plain {x=, y=} table from
---        Sequencer:toXY, which has no opinion on playback interpolation) --
---        `spec.interp` always wins if both are given.
function M.param(spec, opts)
    if M.is_param(spec) then return spec end

    if type(spec) == "number" then
        return setmetatable({ offset = spec, scale = 0 }, Param)
    end

    if type(spec) ~= "table" then
        printc("red", "[sc.lua] param: expected a number or table, got " .. type(spec))
        return setmetatable({ offset = 0, scale = 0 }, Param)
    end

    local xs, ys = spec.x or spec.time, spec.y or spec.val
    local is_pair_list = (xs == nil) and type(spec[1]) == "table"

    if xs or is_pair_list then
        local x, y = {}, {}
        if is_pair_list then
            for i, pair in ipairs(spec) do x[i], y[i] = pair[1], pair[2] end
        else
            for i, v in ipairs(xs) do x[i] = v end
            for i, v in ipairs(ys or {}) do y[i] = v end
        end

        if #x ~= #y then
            printc("red", "[sc.lua] param: x and y lengths differ (" .. #x .. " vs " .. #y
                .. "); the shorter one will read stale data")
        end

        local interp = spec.interp
        if interp == nil and opts then interp = opts.interp end

        return setmetatable({
            offset = spec.offset or 0,
            scale = spec.scale or 1,
            interp = interp,
            env = {
                x = lib_vector.setMetatable(x),
                y = lib_vector.setMetatable(y),
            },
            time_key = opts and opts.time_key or nil,
            val_key = opts and opts.val_key or nil,
        }, Param)
    end

    local interp = spec.interp
    if interp == nil and opts then interp = opts.interp end

    return setmetatable({
        offset = spec.offset or 0,
        scale = spec.scale or 0,
        interp = interp,
    }, Param)
end

--- Resamples the envelope to `n` evenly spaced points, optionally through an
--- easing function applied to each segment's phase. This is how curves are
--- supported: PhraseLib only interpolates linearly, so a curve is baked into
--- extra points here rather than needing anything server-side.
--- Errors -- deliberately not a silent no-op -- if this Param has no envelope.
--- @return table a new Param
function Param:resample(n, ease)
    if not self.env then
        error("[sc.lua] Param:resample called on a Param with no envelope "
            .. "(offset/scale only) -- nothing to resample")
    end

    n = math.max(2, math.floor(n or 32))
    local e = self.env
    if #e.x < 2 then return self end

    local x0, x1 = e.x[1], e.x[#e.x]
    local nx, ny = {}, {}

    for i = 1, n do
        local t = x0 + ((i - 1) / (n - 1)) * (x1 - x0)

        -- locate the segment containing t
        local seg = #e.x - 1
        for j = 1, #e.x - 1 do
            if t <= e.x[j + 1] then seg = j break end
        end

        local span = e.x[seg + 1] - e.x[seg]
        local ph = (span > 0) and ((t - e.x[seg]) / span) or 0
        if ease then ph = ease(ph) end

        nx[i] = t
        ny[i] = e.y[seg] + (e.y[seg + 1] - e.y[seg]) * ph
    end

    return M.param({ x = nx, y = ny, offset = self.offset, scale = self.scale, interp = self.interp },
        { time_key = self.time_key, val_key = self.val_key })
end

--- Mirrors the envelope in phase. Returns a new Param. Errors -- deliberately
--- not a silent no-op -- if this Param has no envelope.
function Param:reverse()
    if not self.env then
        error("[sc.lua] Param:reverse called on a Param with no envelope "
            .. "(offset/scale only) -- nothing to reverse")
    end

    local e = self.env
    local n = #e.x
    if n == 0 then return self end

    local x1 = e.x[n]
    local nx, ny = {}, {}
    for i = 1, n do
        nx[i] = x1 - e.x[n - i + 1]
        ny[i] = e.y[n - i + 1]
    end
    return M.param({ x = nx, y = ny, offset = self.offset, scale = self.scale, interp = self.interp },
        { time_key = self.time_key, val_key = self.val_key })
end

--- Expands into the five real synth argument names PhraseLib expects.
--- `base` is the args key: "ampEnv" -> amp_offset/amp_scale/amp_xBuf/
--- amp_yBuf, and a key with no "Env" suffix is used as the prefix directly
--- ("amp" -> the same names). See docs/phrase-param-design.md.
---
--- The x table is checked and closed HERE, not at construction, so that
--- manipulating x afterwards (e.g. `p.env.x = p.env.x * 0.5`) can neither
--- rescale the end mark nor slip an out-of-order point past the check. An x
--- that decreases anywhere is an error, not a warning: PhraseLookup would
--- read the decrease as the end of the table and play the truncated
--- envelope with no report anywhere a cue author can see.
--- @return table map of { [argName] = value }
function Param:expand(base)
    local prefix = tostring(base):gsub("Env$", "")

    local out = {
        [prefix .. "_offset"] = self.offset,
        [prefix .. "_scale"] = self.scale,
    }
    if self.interp ~= nil then out[prefix .. "_interp"] = self.interp end

    if self.env then
        local time_key = self.time_key or (prefix .. "_xBuf")
        local val_key = self.val_key or (prefix .. "_yBuf")

        local n = #self.env.x
        if n > 0 then
            local x, y = {}, {}
            for i = 1, n do x[i], y[i] = self.env.x[i], self.env.y[i] end

            if x[1] < 0 then
                error(string.format("sc_lib.param '%s': x[1] is %s -- x is a phase and starts at 0",
                    tostring(base), tostring(x[1])))
            end
            for i = 2, n do
                if x[i] < x[i - 1] then
                    error(string.format(
                        "sc_lib.param '%s': x must not decrease, but x[%d] = %s < x[%d] = %s",
                        tostring(base), i, tostring(x[i]), i - 1, tostring(x[i - 1])))
                end
            end

            x[n + 1] = X_END -- the end of the table; y needs no counterpart

            out[time_key] = x
            out[val_key] = y
        end
    end

    return out
end

-- ---------------------------------------------------------------------------
-- sc_lib.phrase(cfg): the shared-clock driver, made structural (LEGACY)
--
-- LEGACY: the counterpart of ~phraseLib.phrase(cfg), for a body that carries
-- its phrases IN-DEF as controls. No current body does -- bodies take plain
-- controls and phrases come from chain stages (sc_lib.chain / map; see SC
-- docs/phrase-chain-plan.md). Kept as a historical option.
--
-- Mirrors ~phraseLib.phrase(cfg)'s shape on the SC side: `dur` is the phrase
-- clock every param in `params` is read against, kept structurally separate
-- from a plain scalar control (`henonFreq_mode`) or a non-phrase buffer arg
-- (`outAmpBuf`) rather than being one more sibling key in a flat args table.
-- Combine the two via array-part splicing in resolve_args -- see
-- docs/phrase-param-design.md.
-- ---------------------------------------------------------------------------

--- @param cfg table { dur=, durName=(e.g. granubuf's "macroDur"), loop=,
---        trig=, start=, ["end"]=, params={ name = M.param(...), ... } }
--- @return table flat map of driver + expanded param controls
function M.phrase(cfg)
    if cfg.dur == nil then
        printc("red", "[sc.lua] phrase: needs `dur`")
    end

    local out = { [cfg.durName or "dur"] = cfg.dur }
    if cfg.loop ~= nil then out.loop = cfg.loop end
    if cfg.trig ~= nil then out.t_trig = cfg.trig end
    if cfg.start ~= nil then out.phraseStart = cfg.start end
    if cfg["end"] ~= nil then out.phraseEnd = cfg["end"] end

    for name, p in pairs(cfg.params or {}) do
        for k, v in pairs(M.param(p):expand(name)) do out[k] = v end
    end

    return out
end

-- ===========================================================================
-- Buffer pool
--
-- Slots are owned by a (node, synth arg name) pair for the lifetime of the
-- node, so an update rewrites the same buffer in place rather than claiming a
-- new one. That keeps a voice's holding set bounded (one slot per buffer arg,
-- however many updates it receives) and lets the C++ side release slots on
-- /n_end. Exhaustion is then a real capacity limit that reports itself, not a
-- silent recycle out from under a running synth.
-- ===========================================================================

local pool_size = 512

--- Configure how many pooled envelope-buffer slots are available.
--- Must match `makeEnvBufPool`'s size on the sclang side, and must fit within
--- the server's numBuffers. Nothing cross-checks those three, so keep them
--- in sync by hand.
function M.configure_pool(count)
    pool_size = count
    sc:configurePool(count)
    print("[sc.lua] Buffer Pool Configured: " .. pool_size .. " slots")
end

-- ---------------------------------------------------------------------------
-- SynthDef argument checking
--
-- scsynth silently ignores an s_new/n_set argument a SynthDef does not have.
-- A typo, or an argument renamed on the SC side, therefore costs a pool buffer
-- and changes the sound with no error anywhere -- `freqSlideBuf` was being sent
-- to `sineSlider`, which has no such argument, for a long time before anyone
-- noticed.
--
-- proj/<name>/synth_controls.lua is generated on every server boot from the
-- SynthDefs actually loaded (ServerFramework.writeSynthControls), so it cannot
-- drift from the server we are talking to. Fails open: no manifest, no checks.
-- ---------------------------------------------------------------------------
local synth_controls = nil          -- nil = not looked up, false = unavailable
local warned_args = {}
local warned_defs = {}
local warned_unset = {}   -- see "Phrase-parameter completeness" below
local warned_collisions = {}   -- see "Array-part splicing" below

-- node ID -> SynthDef name, remembered at spawn so set_persistent (which is
-- given a key or a node_id, never a def) can be checked too.
--
-- Only persistent voices are tracked, because those are killed explicitly and
-- so can be un-tracked; a transient spawn self-frees on doneAction and would
-- leave an entry behind forever. Node IDs are recycled, so a stale entry could
-- mislabel a later node -- spawn() therefore clears any entry for an ID it is
-- handed. Lost on module reload, which just means checking resumes when the
-- next voice spawns.
local node_defs = {}

local function load_synth_controls()
    if synth_controls ~= nil then return synth_controls or nil end
    -- Cleared first so a regenerated manifest is picked up on the next reload
    -- of this module, rather than being pinned for the life of the process.
    package.loaded["synth_controls"] = nil
    local ok, res = pcall(require, "synth_controls")
    synth_controls = (ok and type(res) == "table") and res or false
    if not synth_controls then
        printc("yellow", "[sc.lua] no synth_controls.lua on the package path -- "
            .. "SynthDef argument names are NOT being checked. Boot the SC server to generate it.")
    else
        -- Say so positively too. Otherwise "I see no warnings" is ambiguous
        -- between "nothing is wrong" and "checking never ran".
        local n, names = 0, {}
        for name in pairs(synth_controls) do n = n + 1; names[#names + 1] = name end
        table.sort(names)
        printc("green", "[sc.lua] checking SynthDef args against synth_controls.lua ("
            .. n .. " defs: " .. table.concat(names, ", ") .. ")")
    end
    return synth_controls or nil
end

--- Overrides the generated manifest. For tests, and for anything that wants to
--- supply the table from somewhere other than the package path.
function M.set_synth_controls(tbl)
    synth_controls = tbl or false
    warned_args = {}
    warned_defs = {}
    warned_unset = {}
    warned_collisions = {}
    node_defs = {}
end

--- Warns once per (def, arg) about arguments the SynthDef does not have.
--- Cheap enough to leave on: ~4ns per spawn, against an FFI call and a /b_setn
--- per buffer arg in the same function.
local function check_args(def, arg_map)
    local all = load_synth_controls()
    if not all then return end

    local spec = all[def]
    if not spec then
        if not warned_defs[def] then
            warned_defs[def] = true
            printc("red", "[sc.lua] no SynthDef '" .. tostring(def)
                .. "' in synth_controls.lua -- misspelled, or not in ~synths on the SC side.")
        end
        return
    end

    local seen = warned_args[def]
    for k in pairs(arg_map) do
        if spec[k] == nil then
            if not seen then seen = {}; warned_args[def] = seen end
            if not seen[k] then
                seen[k] = true
                local known = {}
                for name in pairs(spec) do known[#known + 1] = name end
                table.sort(known)
                printc("red", "[sc.lua] " .. def .. " has no arg '" .. tostring(k)
                    .. "' -- the server will ignore it.\n         known: "
                    .. table.concat(known, ", "))
            end
        end
    end
end

-- ---------------------------------------------------------------------------
-- Phrase-parameter completeness
--
-- `check_args` catches an argument name the SynthDef does not have. The other
-- half of the same problem is an argument the SynthDef DOES have and the cue
-- never sends -- which for a PhraseLib phrase param is not "leave it alone",
-- it is an active value, arrived at through three defaults at once:
--
--   makeLookupParam(driver, offset, scale, xBuf, yBuf, ...)
--       value = PhraseLookup(phase, xBuf, yBuf, ...) * scale + offset
--
-- With `<name>_yBuf` left at its default of 0, the read hits buffer 0 -- the
-- 128-frame zeroed null buffer (ServerFramework `allocNullBuffer`) -- so the
-- buffer term is 0 and the parameter is pinned at `<name>_offset`'s default,
-- however elaborate the SynthDef looks. When that default is also 0 the
-- parameter is a hard zero, and a hard zero into a rate or frequency input is
-- silence or a frozen sample, not a quiet version of the intended sound.
--
-- Two shapes, and only one of them is a mistake:
--
--   scale default == 0   the SynthDef author is saying "this param is a
--                        constant unless a cue overrides it". The buffer is
--                        never read. Nothing to report.
--   scale default ~= 0   the author is saying "read the buffer". A cue that
--                        sends neither `<name>Env` nor `<name>_offset` gets the
--                        null buffer, silently.
--
-- Reported at spawn only, never from `set_persistent`: `resolve_args` omits a
-- buffer arg whose pool slot is already claimed, so a live update legitimately
-- carries no yBuf. It is a spawn-time property anyway.
-- ---------------------------------------------------------------------------

--- Groups a manifest spec into PhraseLib phrase-param families.
--- @return table { [base] = { offset = n, scale = n } }
local function phrase_params(spec)
    local fams = {}
    for name in pairs(spec) do
        local base = name:match("^(.+)_scale$")
        if base and spec[base .. "_offset"] and spec[base .. "_yBuf"] then
            fams[base] = {
                offset = spec[base .. "_offset"].default,
                scale = spec[name].default,
            }
        end
    end
    return fams
end

--- Buffer args that are NOT half of a phrase pair -- `outAmpBuf`, `bufPlayer`'s
--- `bufNum`, `granubuf`'s `envBuf`. Shared by the spawn warning and `describe`
--- so the two cannot disagree about what counts as one.
--- @return table sorted array of arg names
local function buffer_args(spec)
    local bufs = {}
    for name in pairs(spec) do
        if (name:match("[Bb]uf$") or name:match("[Bb]ufNum$"))
            and not name:match("_xBuf$") and not name:match("_yBuf$")
            and not name:match("_cBuf$") and not name:match("_bezierBuf$") then
            bufs[#bufs + 1] = name
        end
    end
    table.sort(bufs)
    return bufs
end

--- The scalars that decide the phrase itself rather than any one parameter.
--- `describe` prints these four together on its `[driver]` line, so they are
--- also the four `plain_args` must leave out.
local DRIVER_ARGS = { "dur", "loop", "phraseStart", "phraseEnd" }

--- The suffixes PhraseLib's `phrase` gives a phrase param's base name. A family
--- is recognised by _offset/_scale/_yBuf (see `phrase_params`), but all eight
--- are reported by the family's own line, so all eight are consumed by it.
--- `Param` sends the first five; `_cBuf`/`_bezierBuf`/`_stepQueue` are the
--- def's, reachable as plain args (docs/score-to-sound.md section 4.2).
local FAMILY_SUFFIXES = { "_offset", "_scale", "_xBuf", "_yBuf", "_interp",
    "_cBuf", "_bezierBuf", "_stepQueue" }

--- Everything a SynthDef declares that is none of the above: plain controls
--- like `t_trig`, `bufPlayer`'s `rate`, or a mode switch you have just added --
--- and every argument of a def that uses no phrase params at all (`reverb`).
---
--- Nothing here can fail the null-buffer way, so none of it is ever counted as
--- a problem. It is listed because `describe` is read as the full picture of a
--- def: a param it stays silent about reads as a param that does not exist, so
--- an arg missing from this listing means the manifest has not caught up with
--- the SynthDef, which is worth being able to see at a glance.
--- @return table sorted array of arg names
local function plain_args(spec, fams)
    local claimed = {}
    for _, name in ipairs(DRIVER_ARGS) do claimed[name] = true end
    for _, name in ipairs(buffer_args(spec)) do claimed[name] = true end
    for base in pairs(fams) do
        for _, suffix in ipairs(FAMILY_SUFFIXES) do claimed[base .. suffix] = true end
    end

    local rest = {}
    for name in pairs(spec) do
        if not claimed[name] then rest[#rest + 1] = name end
    end
    table.sort(rest)
    return rest
end

--- Warns once per (def, arg) about the spawns that will make no sound. Two
--- cases, both of which resolve to the same cause -- an unsent buffer arg reads
--- bufnum 0, the zeroed null buffer that `allocNullBuffer` pins there:
---
---   a phrase param   `scale` wants a buffer, none was sent, and `offset` is 0,
---                    so the param is exactly 0 for the whole phrase -- silence,
---                    or a frozen sample if it feeds a rate input.
---   a routing buffer  `outAmpBuf` unsent means `~synthOutputWrapper` reads 0 for
---                    every send amplitude and the voice goes to no bus at all.
---                    `bufPlayer`'s `bufNum` fails the same way.
---
--- Both are unconditional: there is no reading of either that produces sound, so
--- neither can be a deliberate choice.
---
--- Three neighbouring cases are deliberately NOT warned about:
---
---   scale 0 + offset    a constant, on purpose.
---   scale 0 + an env    the env is ignored, also on purpose -- pinning the
---                       param to a constant while leaving the envelope in
---                       place is how you check whether the envelope was what
---                       you were hearing. Warning here would nag at the
---                       technique. `M.describe` states it as a fact instead,
---                       which is what you want when you call it deliberately.
---   a non-zero default  a sentinel, not a null-buffer read -- `granubuf`'s
---                       `envBuf` is -1 and means "no envelope", which is valid.
--- The two routing buffers fail in a specific, nameable way, from opposite ends
--- of the signal path -- and both are invisible: the synth starts, the node tree
--- looks right, and it makes no sound.
---
--- The index spaces are NOT the same and that is the trap worth naming here.
--- `outAmpBuf` is indexed by GAIN SLOT (a ~renders name), which is what `sc_lib.mix{}` pads against. `inAmpBuf` is indexed
--- by ~sends POSITION, so `mix{}` is the wrong builder for it -- one entry out
--- of step and a level lands on the wrong bus, silently. A persistent node
--- should declare its levels in ~nodes (`in: ( reverb: 1.0 )`) rather than have
--- a cue send them at all.
local SILENT_BUF = {
    outAmpBuf = {
        " -- every send amplitude is 0 and this voice is routed nowhere.",
        " = sc_lib.mix{ main = 1.0 }.",
    },
    inAmpBuf = {
        " -- every input gain is 0, so this reads its bus and hears SILENCE.",
        " via sc_lib.dynamic_input(\"<sendName>\", 1.0), which fills `in` and"
            .. " `gainSlot` alongside it -- a spawned reader needs all three, and"
            .. " the vector is indexed by ~sends ORDER, NOT by gain slot (mix{}"
            .. " is outAmpBuf's index space, not this one). A persistent node"
            .. " declares reads: [ \\<sendName> ] and in: ( <sendName>: 1.0 ) in"
            .. " its ~nodes entry instead.",
    },
}

local function check_silent_defaults(def, arg_map)
    local all = load_synth_controls()
    local spec = all and all[def]
    if not spec then return end

    local seen = warned_unset[def]
    local function once(key, msg)
        if not seen then seen = {}; warned_unset[def] = seen end
        if seen[key] then return end
        seen[key] = true
        printc("red", "[sc.lua] " .. def .. ": " .. msg
            .. "\n         sc_lib.describe(params) prints every param.")
    end

    for base, fam in pairs(phrase_params(spec)) do
        local scale = arg_map[base .. "_scale"] or fam.scale
        local offset = arg_map[base .. "_offset"] or fam.offset
        local env = arg_map[base .. "_yBuf"]

        if scale ~= 0 and not env and offset == 0 then
            once(base, "'" .. base .. "' is 0 for the whole phrase -- " .. base
                .. "_scale is " .. tostring(scale) .. " but no " .. base
                .. "Env was sent, so it reads the null buffer, and " .. base
                .. "_offset is 0. Send " .. base .. "Env = sc_lib.param{...}, or "
                .. base .. "_offset = <value>.")
        end
    end

    for _, name in ipairs(buffer_args(spec)) do
        if arg_map[name] == nil and spec[name].default == 0 then
            local how = SILENT_BUF[name]
            once(name, "'" .. name .. "' was not sent, so it reads buffer 0, the "
                .. "null buffer" .. (how and how[1] or " (all zeros).")
                .. " Send " .. name .. (how and how[2] or " = <bufnum>."))
        end
    end
end

-- ---------------------------------------------------------------------------
-- Array-part splicing
--
-- The legacy `sc_lib.phrase(cfg)` (in-def phrase controls, which no current
-- body has) returns a flat arg-map (driver controls + expanded
-- phrase params), and a spawn call combines it with plain scalar/buffer args
-- by placing it in the ARRAY part of `args` alongside them:
--
--     args = { sc_lib.phrase{...}, henonFreq_mode = 1, outAmpBuf = ... }
--
-- `flatten_args` does the one pass this needs: splice every array-part
-- sub-table's keys in, then the string-keyed part of `args` itself, warning
-- (once per key, not per call -- this runs at frame rate) rather than
-- silently overwriting on a collision between sources. See
-- docs/phrase-param-design.md for why this replaced a standalone `merge()`.
-- `warned_collisions` is declared up near the other warned_* state (so
-- M.set_synth_controls's reset covers it too), not here.
-- ---------------------------------------------------------------------------

local function flatten_args(args)
    if not args then return {} end

    local flat = {}
    local function splice(source)
        for k, v in pairs(source) do
            if type(k) ~= "number" then
                if flat[k] == nil then
                    flat[k] = v
                elseif not warned_collisions[k] then
                    warned_collisions[k] = true
                    printc("yellow", "[sc.lua] resolve_args: '" .. tostring(k)
                        .. "' is set by more than one source in the same args table -- "
                        .. "keeping the first, ignoring the rest.")
                end
            end
        end
    end

    for _, sub in ipairs(args) do
        if type(sub) == "table" then splice(sub) end
    end
    splice(args)

    return flat
end

--- Checks a spawn against the SynthDef's defaults and prints what each param
--- will actually do -- the "what am I forgetting" view, in one call.
---
--- Takes the same table you are about to hand to `spawn`, so there is nothing
--- to keep in sync:
---
---     local params = { def = "noiseSynth", args = { ... } }
---     sc_lib.describe(params)
---     sc_lib.spawn(outputBundle, params)
---
--- Also accepts `(def, args)` separately, and a bare `def` to see the
--- SynthDef's resting state -- what its defaults alone would do, which is how
--- to read a def you have just written.
---
--- Every argument in the manifest appears exactly once, under one of four
--- headings: phrase families (`freq` for `freqOffset`/`freqScale`/`freqEnv`),
--- buffer args, plain controls, and the `[driver]` line. Nothing is filtered,
--- so an argument that does NOT appear is not in the manifest -- regenerate
--- with `~writeControls.()`.
---
--- Reads the generated manifest only. No server round-trip and no side effects
--- (it touches neither the buffer pool nor an output bundle), so it is safe to
--- call from `init` before a bundle exists -- but it therefore describes the
--- SynthDefs from the last `~writeControls.()`, not the running server.
function M.describe(def, args)
    -- The spawn-params shape: describe(params) where params is what spawn takes.
    if type(def) == "table" then
        args = def.args
        def = def.def or def.name
    end

    local all = load_synth_controls()
    if not all then return end

    local spec = all[def]
    if not spec then
        printc("red", "[sc.lua] describe: no SynthDef '" .. tostring(def)
            .. "' in synth_controls.lua")
        return
    end

    -- Resolve args to the names the server sees, without touching the pool or
    -- the output bundle: describe must be safe to call anywhere, including
    -- from init before a bundle exists.
    local sent = {}
    for k, v in pairs(flatten_args(args)) do
        if M.is_param(v) then
            for arg_name, val in pairs(v:expand(k)) do sent[arg_name] = val end
        else
            sent[k] = v
        end
    end

    local fams = phrase_params(spec)
    local bases = {}
    for base in pairs(fams) do bases[#bases + 1] = base end
    table.sort(bases)

    local problems = 0

    printc("cyan", "[sc.lua] " .. def .. " -- what this spawn will do")
    for _, base in ipairs(bases) do
        local fam = fams[base]
        local scale = sent[base .. "_scale"] or fam.scale
        local offset = sent[base .. "_offset"] or fam.offset
        local env = sent[base .. "_yBuf"]
        local color, how

        -- Scale is tested BEFORE the env, not after. `value = buffer * scale +
        -- offset`, so scale 0 discards the buffer term entirely -- an env sent
        -- alongside `<name>Scale = 0` is dead code that still costs a pool slot
        -- and a /b_setn, and reading the env first would report it as driving
        -- the param. That combination is easy to arrive at while narrowing a
        -- param down to a constant by ear, so it gets its own line.
        if scale == 0 then
            if env then
                color = "yellow"
                how = string.format("constant %s  -- env sent but IGNORED (scale 0)",
                    tostring(offset))
            else
                color = "dim"
                how = string.format("constant %s  (scale 0, buffer never read)", tostring(offset))
            end
        elseif env then
            -- A Param's envelope, or a raw array written straight into the yBuf slot.
            local ys = (M.is_param(env) and env.env and env.env.y) or (type(env) == "table" and env)
            local lo, hi = nil, nil
            if ys and ys[1] then
                lo, hi = ys[1], ys[1]
                for _, y in ipairs(ys) do
                    if y < lo then lo = y end
                    if y > hi then hi = y end
                end
            end
            color = "green"
            how = string.format("env %s pts, y %s..%s  * %s + %s",
                tostring(ys and #ys or "?"), tostring(lo), tostring(hi),
                tostring(scale), tostring(offset))
        elseif offset == 0 then
            color = "red"
            problems = problems + 1
            how = string.format("HARD 0  (scale %s wants a buffer, none sent)", tostring(scale))
        else
            color = "yellow"
            how = string.format("pinned %s  (scale %s, but no env sent -> null buffer)",
                tostring(offset), tostring(scale))
        end

        printc(color, string.format("           %-16s %s", base, how))
    end

    -- Buffer args that are NOT part of a phrase family -- outAmpBuf above all.
    -- These are the other way a spawn goes silent while looking complete, and
    -- the reason is the same null buffer: `~synthOutputWrapper` reads the send
    -- amplitudes with Index.kr(outAmpBuf, i), so leaving it at its default of 0
    -- reads 128 zeroed frames and the synth is routed nowhere at all -- every
    -- bus gets sig * 0. bufPlayer's `bufNum` fails identically.
    --
    -- Buffer 0 being the null buffer is a project invariant, pinned by
    -- ServerFramework `allocNullBuffer` (bufnum: 0, then .zero), so a default of
    -- 0 on a buffer arg reliably means "reads silence". A non-zero default is a
    -- deliberate sentinel (granubuf's envBuf is -1) and gets no complaint.
    for _, name in ipairs(buffer_args(spec)) do
        local v = sent[name]
        if v ~= nil then
            local n = type(v) == "table" and #v or nil
            printc("green", string.format("           %-16s sent%s", name,
                n and (" (" .. n .. " vals)") or (" " .. tostring(v))))
        elseif spec[name].default == 0 then
            problems = problems + 1
            printc("red", string.format("           %-16s NOT SENT -> buffer 0, the null buffer%s",
                name, name == "outAmpBuf" and " -- synth is routed nowhere, silent" or " (reads zeros)"))
        else
            printc("dim", string.format("           %-16s not sent, default %s", name,
                tostring(spec[name].default)))
        end
    end

    -- Plain controls -- no buffer behind them, so the only question is whether
    -- this spawn overrides the default, and neither answer is a defect. They
    -- are printed anyway: a def with no phrase params at all (`reverb`) would
    -- otherwise describe as nothing but a row of dashes, and a control added to
    -- a SynthDef since the last `~writeControls.()` shows up as absent here
    -- rather than as no output at all.
    for _, name in ipairs(plain_args(spec, fams)) do
        local v = sent[name]
        if v ~= nil then
            local n = type(v) == "table" and #v or nil
            printc("green", string.format("           %-16s sent%s", name,
                n and (" (" .. n .. " vals)") or (" " .. tostring(v))))
        else
            printc("dim", string.format("           %-16s default %s", name,
                tostring(spec[name].default)))
        end
    end

    -- Scalars worth seeing next to the above: they decide the phrase itself, and
    -- an env's x values are phrase phase (0..1), not seconds, so `dur` is what
    -- turns them into time. "-" means the SynthDef has no such arg -- granubuf
    -- calls its own `macroDur`, so its driver line is mostly dashes.
    -- Kept to DRIVER_ARGS, which is what `plain_args` withholds for this line.
    local function scalar(name)
        local v = sent[name]
        if v == nil and spec[name] then v = spec[name].default end
        return v == nil and "-" or tostring(v)
    end
    printc("dim", string.format("           %-16s dur %s  loop %s  phrase %s..%s",
        "[driver]", scalar("dur"), scalar("loop"),
        scalar("phraseStart"), scalar("phraseEnd")))

    -- A verdict, so this reads as a check and not just a dump. Counts only the
    -- unambiguous defects (a param that is exactly 0, a buffer arg pointing at
    -- the null buffer); yellow lines are judgement calls and are not counted.
    if problems > 0 then
        printc("red", string.format("           -> %d thing%s will be silent or frozen",
            problems, problems == 1 and "" or "s"))
    else
        printc("green", "           -> nothing missing")
    end

    return problems
end

--- THE single place a pooled buffer is written. Every spawn/set path goes
--- through here so that termination, ownership and bundling stay consistent.
--- @return number|nil buf_id, boolean is_new
local function write_pool_arg(output, node_id, arg_name, data)
    local buf_id, is_new = sc:poolBufferFor(node_id, arg_name)
    if not buf_id or buf_id < 0 then
        -- The manager owns this diagnostic: it can tell "server not booted yet"
        -- (normal at startup, warned once) from "pool actually exhausted", and
        -- can throttle. Printing here instead would spam once per arg per frame.
        return nil, false
    end
    M.set_buffer(output, buf_id, data)
    return buf_id, is_new
end

--- Resolves an args table into the flat scalar map that goes into /s_new or
--- /n_set, writing any buffer-valued args into pooled buffers on the way.
---
--- Buffer args are only included in the returned map when the slot was newly
--- claimed: after that the synth is already pointing at the right bufnum and
--- rewriting the contents is enough. That is what makes a per-frame update of
--- a plain buffer arg (`outAmpBuf`, say) cost one /b_setn instead of a slot
--- plus an /n_set. A Param's offset/scale/interp are NOT buffer args -- they
--- are the param's own value, not a pointer -- so re-sending a Param always
--- resends them via /n_set alongside any rewritten envelope buffers. This is
--- deliberate, not something to "fix" by skipping unchanged values: it is a
--- handful of floats on a control already going out that tick, both sides are
--- lagged (`offsetLag`/`scaleLag`) so an unchanged value re-arriving is a
--- no-op sonically, and it is what makes a Param the single source of truth
--- for a param's whole state -- no more split-brain between an envelope and a
--- separately-tracked offset/scale that could silently disagree.
---
--- The third return value is false when a buffer-valued arg could not be
--- resolved -- the pool is unmapped (server not up yet) or exhausted. Callers
--- creating a NEW synth should skip it entirely in that case: a synth spawned
--- without its envelope buffers reads bufnum 0, the null buffer, so it is
--- silent anyway while still consuming a node ID and a Janitor registration.
--- @return table target_map, boolean has_args, boolean buffers_ok
function M.resolve_args(output, node_id, args, target_map)
    target_map = target_map or {}
    if not args then return target_map, false, true end

    local flat = flatten_args(args)

    local has_args = false
    local buffers_ok = true

    --- @return boolean rewritten  true when the slot was already this node's
    local function pool(arg_name, data)
        local buf_id, is_new = write_pool_arg(output, node_id, arg_name, data)
        if not buf_id then
            buffers_ok = false
            return false
        elseif is_new then
            target_map[arg_name] = buf_id
            has_args = true
            return false
        end
        return true
    end

    -- A Param's xBuf/yBuf landing on a slot this node ALREADY owns is an
    -- in-place rewrite under a running PhraseLookup, which re-reads the
    -- values live but caches the table's LENGTH -- so the same tick fires the
    -- def's shared `t_reload` (a .tr control, it resets itself), or a shorter
    -- or longer envelope keeps playing at the old length.
    local reload = false

    for k, v in pairs(flat) do
        if M.is_param(v) then
            -- offset/scale/interp are scalars; xBuf/yBuf (only present when
            -- this Param has an envelope) are the pooled pair, into the same
            -- bundle.
            for arg_name, data in pairs(v:expand(k)) do
                if type(data) == "table" then
                    if pool(arg_name, data) then reload = true end
                else
                    target_map[arg_name] = data
                    has_args = true
                end
            end
        elseif type(v) == "table" then
            pool(k, v)
        else
            target_map[k] = v
            has_args = true
        end
    end

    if reload then
        target_map.t_reload = 1
        has_args = true
    end

    return target_map, has_args, buffers_ok
end

--- Back-compat shim for the old signature. Prefer M.resolve_args.
function M.process_args(osc_bundle, args, target_map, node_id)
    local _, has_args = M.resolve_args(osc_bundle, node_id, args, target_map)
    return has_args
end

--- Resolves spawn/spawn_persistent's before=/after=/group= params into the
--- (add_action, target_id) pair /s_new takes. before=/after= win over group=
--- if both are given (warned, not an error -- easy to leave a stale group=
--- in place while adding before=). An unresolvable before=/after= key has no
--- safe fallback, so it fails the whole spawn rather than guessing a
--- placement -- same shape as resolve_args' buffers_ok.
--- @return integer|nil add_action, integer|nil target_id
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

function M.spawn(output, params)
    local synth_name = params.def
    if not synth_name then
        -- Falling back to "default" silently is how `name =` typos survive:
        -- the cue looks fine and the wrong synth plays. Say so instead.
        if params.name then
            printc("red", "[sc.lua] spawn: use 'def', not 'name' -- got name='"
                .. tostring(params.name) .. "'. Spawning it as the SynthDef.")
            synth_name = params.name
        else
            printc("red", "[sc.lua] spawn: missing 'def' (SynthDef name); using \"default\"")
            synth_name = "default"
        end
    end

    -- 1. Duration Logic (Janitor needs ms)
    local janitor_duration = params.duration
    if not janitor_duration then
        -- `dur` may sit in the array part of args (a spliced-in arg-map such as the
        -- legacy sc_lib.phrase() result) rather than as a top-level key, so this goes through the
        -- same flattening resolve_args does below.
        local flat_args = flatten_args(params.args)
        if flat_args.dur then
            -- Fallback: Use synth 'dur' arg (seconds) -> ms
            janitor_duration = flat_args.dur * 1000
        else
            janitor_duration = 1000 -- Default
        end
    end

    -- 2. Resolve where it lands. Before allocating anything: an
    -- unresolvable before=/after= target means there is nothing sane to
    -- allocate a node ID or a Janitor slot for.
    local add_action, target_id = resolve_order("spawn", params)
    if not target_id then return nil end

    -- 3. Get Node ID
    local node_id = params.node_id
    local we_allocated = false
    if not node_id then
        node_id = sc:nextID(synth_name, janitor_duration)
        we_allocated = true
    end

    -- Node IDs are recycled. If this one used to belong to a persistent voice,
    -- drop the old association rather than letting it mislabel this synth.
    node_defs[node_id] = nil

    -- Buffer-valued args are pooled against this node, so they are released
    -- when it ends. On a fresh node every slot is newly claimed, so every
    -- bufnum lands in the /s_new args.
    local final_args, _, buffers_ok = M.resolve_args(output, node_id, params.args)

    -- Don't spawn a synth we already know is broken. Without its buffers it
    -- would read bufnum 0 (silence) while still taking a node ID and a Janitor
    -- slot. The manager has already said why, once, so stay quiet here.
    --
    -- Hand back what was claimed on the way: resolve_args pools per arg, so a
    -- synth with three buffer args that fails on the third is still holding two
    -- slots for a node that will never exist and never send /n_end. The Janitor
    -- would eventually reclaim these, but only after the node's expected
    -- duration -- long enough for a burst of failures to exhaust the pool.
    if not buffers_ok then
        if we_allocated then sc:releaseNode(node_id) end
        return nil
    end

    -- After expansion, so this sees the real names (freqTimeBuf/freqValBuf,
    -- not freqEnv) -- which is the level scsynth actually checks against.
    check_args(synth_name, final_args)
    check_silent_defaults(synth_name, final_args)

    -- Support separate .buffers table for backward compatibility / explicit separation
    if params.buffers then
        for k, v in pairs(params.buffers) do
            local buf_id = M.alloc_buffer(output, node_id, v)
            if buf_id then
                final_args[k] = buf_id
            end
        end
    end

    -- 4. Construct /s_new
    -- /s_new, name, id, action, target, [args...]
    local s_new_msg = { prefix("/s_new"), synth_name, node_id, add_action, target_id }

    -- adding s_new synth args
    for k, v in pairs(final_args) do
        table.insert(s_new_msg, k)
        table.insert(s_new_msg, v)
    end
    
    output:add(unpack(s_new_msg))

    return node_id
end

--- Spawns a persistent synth that survives cue reloads.
--- Uses persistentID(key) for name-based node tracking. No janitor registration.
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
-- @return node_id (int), is_new (bool)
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

    -- Resolve where it lands before reserving the key: an unresolvable
    -- before=/after= target means there is nothing sane to reserve it for.
    local add_action, target_id = resolve_order("spawn_persistent", params)
    if not target_id then return nil, false end

    -- Get or create persistent ID (survives reload)
    local node_id, is_new = sc:persistentID(key, true)
    
    if not is_new then
        -- Already exists - just update it
        M.set_persistent(output, { node_id = node_id, args = params.args })
        printc("red", "[sc.lua] M.spawn_persistent error, synth already exists: " .. key .. " (ID: " .. node_id .. ")")
        -- printc("blue", "[sc.lua] spawn_persistent: updating existing node " .. key .. " (" .. node_id .. ")")
        return node_id, false
    end
    
    -- New node - spawn it
    local final_args, _, buffers_ok = M.resolve_args(output, node_id, params.args)

    -- Same as spawn, plus: persistentID(key, true) has already reserved the
    -- key, so release it. Otherwise the next call believes the synth exists
    -- and quietly downgrades to set_persistent against a node that was never
    -- created.
    --
    -- releaseNode matters more here than in spawn: a persistent node is not
    -- Janitor-tracked, so nothing would ever reclaim its ID or its pool slots.
    if not buffers_ok then
        sc:releaseNode(node_id)
        sc:clearPersistentID(key)
        return nil, false
    end

    check_args(synth_def, final_args)

    -- No check_unset here, deliberately. "Spawn bare, then drive it with
    -- set_persistent" is the whole point of a persistent voice, so an unset
    -- phrase param is normal on this path and warning about it would train you
    -- to ignore the warning on the transient path, where it is always right.
    -- Use `M.describe` when a persistent voice is the silent one.

    -- Remembered so set_persistent, which only ever sees a key or a node ID,
    -- can be checked against the same SynthDef.
    node_defs[node_id] = synth_def

    local s_new_msg = { prefix("/s_new"), synth_def, node_id, add_action, target_id }
    for k, v in pairs(final_args) do
        table.insert(s_new_msg, k)
        table.insert(s_new_msg, v)
    end
    output:add(unpack(s_new_msg))
    return node_id, true
end

--- Sets control parameters for a persistent node.
-- Can use explicit node_id or resolve by key/name (if C++ mapping exists).
-- @param output (userdata) MapOSC bundle
-- @param params (table) { key="blob_3", node_id=2000, args={...} }
function M.set_persistent(output, params)
    local node_id = params.node_id
    local is_new = false
    -- If no explicit ID, try to resolve by key or name
    local key = params.key or params.name
    if not node_id and key then
        -- Returns id, is_new
        node_id, is_new = sc:persistentID(key, false)
    end

    if not node_id or node_id < 0 then
        warn_unknown_key("set_persistent", key, node_id)
        return
    end

    -- Same choke point as spawn. Buffer args reuse the slot this node already
    -- owns, so a per-frame update is one /b_setn with no new slot -- the synth
    -- is already pointing at the right bufnum. A Param rewritten that way
    -- does add `t_reload = 1` to the /n_set, so PhraseLookup re-reads the
    -- table's length (see resolve_args); a plain buffer arg sends no /n_set.
    local set_args, has_args = M.resolve_args(output, node_id, params.args)

    -- The def is not passed here, but spawn_persistent recorded it against this
    -- node ID. Absent (a hand-supplied node_id like the static reverb, or after
    -- a module reload) simply means no check, not a warning.
    local def = node_defs[node_id]
    if def then check_args(def, set_args) end

    if has_args then
        local set_msg = { prefix("/n_set"), node_id }
        for k, v in pairs(set_args) do
            table.insert(set_msg, k)
            table.insert(set_msg, v)
        end
        output:add(unpack(set_msg))
    end
    
    return node_id
end

--- Terminates a synth immediately (n_free).
-- @param output (userdata) MapOSC bundle
-- @param id (int or string) Node ID or persistent key name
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
    output:add(prefix("/n_free"), node_id)
end

--- Releases a synth (sets gate=0).
-- Requires the synth to have a 'gate' argument.
-- @param output (userdata) MapOSC bundle
-- @param id (int or string) Node ID or persistent key name
-- @param fadeTime (float, optional) Fade time in seconds (if synth has fadeTime arg)
function M.release(output, id, fadeTime)
    if not id then return end
    local node_id = id
    if type(id) == "string" then
        node_id = sc:persistentID(id, false)
    end
    local msg = {prefix("/n_set"), node_id, "gate", 0}
    if fadeTime then
        table.insert(msg, "fadeTime")
        table.insert(msg, fadeTime)
    end
    output:add(unpack(msg))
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
--- Deliberately NOT Janitor-registered. The Janitor reclaims a node ID after an
--- expected duration, and a group has none of its own -- its lifetime is decided
--- by its children (a stage's doneAction 14) or by an explicit free. Registering
--- it with any duration would hand its ID and its chain buses back while the
--- chain was still playing, which is worse than the leak it would prevent. So a
--- group that nothing frees leaks until the app quits, exactly as a
--- spawn_persistent voice does: `sc_lib.kill(output, group_id)` is the answer,
--- and freeing a group frees every node inside it.
-- @param output (userdata) MapOSC bundle
-- @param params (table) group/before/after/action, same as spawn, plus:
--    - node_id (int, optional): use this ID instead of allocating one
-- @return group_id (int) or nil if before=/after= could not be resolved
function M.spawnGroup(output, params)
    params = params or {}
    local add_action, target_id = resolve_order("spawnGroup", params)
    if not target_id then return nil end

    local group_id = params.node_id or sc:nextID("group")
    output:add(prefix("/g_new"), group_id, add_action, target_id)
    return group_id
end

--- Says why a chain could not get a bus, distinguishing the two cases -- they
--- look identical from the cue (chain returns nil) and have nothing in common
--- as fixes. Width 0 means the app has never been told the pool's geometry.
---
--- Module-level, so it fires once per `require`, and cues clear
--- package.loaded["lib.sc"] on load: one line per cue reload, not one per key
--- press, and it comes back when you re-save the cue to try again.
local warned_chain_pool = false
local function warn_no_chain_pool()
    if warned_chain_pool then return end
    warned_chain_pool = true

    local width = (sc and sc.chainBusWidth) and sc:chainBusWidth() or 0
    if width and width > 0 then
        printc("red", "[sc.lua] chain: the chain bus pool is exhausted -- every "
            .. "slot is held by a chain that is still playing. Raise `count` in "
            .. "the boot script's packChainBusPool, or free some chains: "
            .. "nothing frees one for you unless a stage carries "
            .. "sc_lib.done.freeGroup.")
    else
        printc("red", "[sc.lua] chain: the app has not been told the chain bus "
            .. "pool geometry, so no chain can be built. The boot script sends "
            .. "it as /sc/chainBusPool with /sc/reset, and again in answer to "
            .. "/getBuffers -- so reboot the SC server, or restart the app, "
            .. "whichever started first. If it persists, check that the boot "
            .. "script sets ~chainBusPool from ~serverFramework.packChainBusPool.")
    end
end

--- Works out which stage each stage READS, and therefore which stages need an
--- output bus at all. Shared by nothing else, but kept apart from `chain` so
--- every way a stage list can be malformed is refused in one place, before a
--- node ID or a bus has been claimed.
---
--- `from` names an EARLIER stage, by its `name` or by its index; absent means
--- the previous stage (so a plain list is a plain chain); `false` means no
--- input, for a second source inside one group. Restricting it to earlier
--- stages is what makes list order a topological order -- a cycle cannot be
--- written down, and spawning to the tail in list order always puts a reader
--- after what it reads.
---
--- `map` is the same earlier-stage restriction applied to individual controls
--- instead of the stage's whole audio input: `map = { freq = "freqPhrase" }`
--- resolves "freqPhrase" exactly like `from` (name or index, must be earlier),
--- marks it as a writer so it gets a pooled bus, and returns the resolved
--- (control, source) pairs for `chain` to turn into `/n_mapa` messages. A
--- control named in both `map` and that stage's own `args` is refused --
--- ambiguous, since the map would silently override the value.
--- @return table|nil reads, table|nil writes, table|nil maps -- reads[i] =
---         index i reads, writes[j] = true if anything reads j (by `from` or
---         by `map`), maps[i] = { {control, src}, ... } sorted by control
---         name. nil (all three) after warning.
local function resolve_stage_links(stages)
    local by_name = {}
    for i, stage in ipairs(stages) do
        if stage.name ~= nil then
            if by_name[stage.name] then
                printc("red", "[sc.lua] chain: two stages are called '"
                    .. tostring(stage.name) .. "'. A name is how a later stage "
                    .. "says which one it reads, so it has to pick one of them.")
                return nil
            end
            by_name[stage.name] = i
        end
    end

    -- Shared by `from` and `map`: resolve a name/index/nil to a stage index,
    -- or nil with a warning already printed.
    local function resolve_source(i, raw, what)
        if type(raw) == "number" then return raw end
        local src = by_name[raw]
        if not src then
            printc("red", "[sc.lua] chain: stage " .. i .. " " .. what .. " '"
                .. tostring(raw) .. "', which is not the name of any stage. "
                .. "Give the stage it reads a `name = \"...\"`.")
            return nil
        end
        return src
    end

    local reads, writes, maps = {}, {}, {}
    for i, stage in ipairs(stages) do
        local from = stage.from
        local src
        if from == false then
            src = nil                      -- a second source: reads nothing
        elseif from == nil then
            src = (i > 1) and (i - 1) or nil
        else
            src = resolve_source(i, from, "reads")
            if src == nil then return nil end
        end

        if src ~= nil then
            if src < 1 or src >= i then
                printc("red", "[sc.lua] chain: stage " .. i .. " reads stage "
                    .. tostring(src) .. ". A stage may only read one BEFORE it "
                    .. "-- that is what makes list order execution order, and "
                    .. "what makes a feedback loop impossible to write down.")
                return nil
            end
            reads[i] = src
            writes[src] = true
        end

        if stage.map ~= nil then
            if type(stage.map) ~= "table" then
                printc("red", "[sc.lua] chain: stage " .. i .. "'s map must be "
                    .. "a table of control = source pairs, e.g. "
                    .. "{ freq = \"freqPhrase\" }. Got "
                    .. tostring(type(stage.map)) .. ".")
                return nil
            end

            -- Sorted so /n_mapa comes out in a deterministic order regardless
            -- of Lua's table iteration order.
            local controls = {}
            for control in pairs(stage.map) do
                table.insert(controls, control)
            end
            table.sort(controls)

            local stage_maps = {}
            for _, control in ipairs(controls) do
                if stage.args and stage.args[control] ~= nil then
                    printc("red", "[sc.lua] chain: stage " .. i .. " maps '"
                        .. control .. "', which is also a key in its own args. "
                        .. "That is ambiguous -- the map would silently "
                        .. "override the value -- so pick one.")
                    return nil
                end

                local map_src = resolve_source(i, stage.map[control], "maps '"
                    .. control .. "' to")
                if map_src == nil then return nil end
                if map_src < 1 or map_src >= i then
                    printc("red", "[sc.lua] chain: stage " .. i .. " maps '"
                        .. control .. "' to stage " .. tostring(map_src)
                        .. ". A map may only reach a stage BEFORE it -- same "
                        .. "rule as `from`, so a feedback loop cannot be "
                        .. "written down.")
                    return nil
                end

                writes[map_src] = true
                table.insert(stage_maps, { control, map_src })
            end
            maps[i] = stage_maps
        end
    end
    return reads, writes, maps
end

--- Assembles several synths into one logical unit: source -> distortion ->
--- filter, each stage writing the next one's input through a private bus, all
--- of them inside one freshly-created group.
---
--- The group is what makes this one unit rather than N tracked voices. Freeing
--- it frees every stage; a stage whose phrase was built with `doneAction: 14`
--- (Done.freeGroup) frees it when that phrase ends, which is how a chain's
--- lifetime is decided by the audio graph rather than by Lua polling; and the
--- link buses are pooled against the GROUP, so they come back through the same
--- /n_end path a voice's buffers do, with nothing group-aware anywhere.
---
--- Stages are spawned to the TAIL of the group in list order, so a stage runs
--- after everything it reads and sees it in the same block. The buses come from
--- the pool the boot script declared (~chainBusPool, sent as /sc/chainBusPool);
--- every stage's `\link chans:` must match its width.
---
--- NOT ONLY A LINE. `from` lets a stage name which earlier stage it reads, so
--- one source can feed several effects in parallel -- and that costs ONE bus,
--- not one per reader, because `In.ar` does not consume a bus:
---
---     stages = {
---         { name = "src", def = "noiseSynth" },
---         { def = "distortStage", from = "src" },   -- both read \
---         { def = "distortStage", from = "src" },   -- ...the same bus
---     }
---
--- The two readers share the `chainOut` gain SLOT but have their own outAmpBuf
--- buffers, so a `mix{}` per stage still sets their levels apart.
---
--- The wiring convention is two control names, and it is why nothing here needs
--- to know anything about a particular def: the writer's `out` (built by
--- ~synthOutputWrapper for an `out:` or `link:` offer) and the reader's `in` (built by
--- ~synthInputWrapper for a numeric `from:`). A stage that names its own
--- controls opts out of `chain` and wires them by hand.
---
--- A source's own renderings still play. `chain` never touches a level -- those
--- are the cue's, per the rule that an instrument's choices stay at the call
--- site -- so chaining `noiseSynth` into a distortion and giving BOTH `encoded`
--- and `chainOut` a level is parallel dry/wet, not a series insert. Zero the
--- source's own slot for a true insert.
---
--- `map` connects an earlier stage's link bus to a plain control via
--- `/n_mapa` (audio-rate; the bus's channel 0), instead of that control
--- reading a constant or its own buffer -- for a control a def was not
--- written to read through `in`. A later `/n_set` of that control UNMAPS it
--- (scsynth resets the mapping when a control is set directly): a feature,
--- since a cue can always take a param back with a plain set, and a trap,
--- since it silently disconnects a phrase that was supposed to keep driving
--- it. And a stage with `map` still defaults to reading the PREVIOUS stage
--- through `in`, same as any other stage -- a stage with no link input at all
--- needs its own `from = false`:
---
---     stages = {
---         { name = "drv",  def = "phraseDriver", args = { dur = 2 } },
---         { name = "freqP", def = "phrase", from = "drv", args = { val = sc_lib.param{...} } },
---         { name = "ampP",  def = "phrase", from = "drv", args = { val = sc_lib.param{...} } },
---         { def = "sine", from = false, map = { freq = "freqP", amp = "ampP" } },
---     }
-- @param output (userdata) MapOSC bundle
-- @param cfg (table)
--    - stages (array, required): per stage,
--         { def=, args=, duration=, name=, from=, map= }. (`def` is nil on a
--         send{} stage; chain fills it in.)
--         `name` (string, optional) is how a later stage refers to this one.
--         `from` (string|int|false, optional) names the EARLIER stage this one
--         reads; absent = the previous stage, `false` = nothing (a second
--         source inside the same group).
--         `map` (table, optional): { control = source, ... } -- wires an
--         EARLIER stage's link bus straight onto a control via `/n_mapa`,
--         resolved the same way as `from` (name or index, must be earlier).
--         A control named in both `map` and `args` is refused.
--         sc_lib.render{} / sc_lib.send{} build the routing stages; a send has
--         no `def` (chain picks send<inW>to<destW> from the source's width).
--    - key (string, optional): register the group under this persistent key,
--         as spawn_persistent does -- set_persistent / kill then address the
--         whole chain. A key already running is refused.
--    - group / before / after / action: where the chain's GROUP lands, exactly
--         as on spawn. Defaults to the voice group.
-- @return group_id (int), stage_ids (table) -- indexed by position AND by any
---        `name` a stage was given. nil if the chain could not be built (a
---        malformed stage list, an exhausted bus pool, an unresolvable
---        placement, a stage whose buffers could not be served); nothing is
---        left half-spawned in any of those cases.
local finish_send_stages   -- defined with M.send below

function M.chain(output, cfg)
    cfg = cfg or {}
    local stages = cfg.stages
    if type(stages) ~= "table" or #stages < 1 then
        printc("red", "[sc.lua] chain: needs stages = { {def=...}, {def=...} }")
        return nil
    end

    -- A helper that refused (sc_lib.render{} with a bad `to`, say) leaves a
    -- nil in the list, and # may then stop short of it -- dropping every stage
    -- after the hole without a word. Count the real extent instead.
    local last = 0
    for k in pairs(stages) do
        if type(k) == "number" and k > last then last = k end
    end
    for i = 1, last do
        if stages[i] == nil then
            printc("red", "[sc.lua] chain: stage " .. i .. " is nil (a helper refused it) -- not building.")
            return nil
        end
    end

    -- Refused before anything is claimed, so a typo costs nothing to recover.
    local reads, writes, maps = resolve_stage_links(stages)
    if not reads then return nil end
    local defs = finish_send_stages(stages, reads)
    if not defs then return nil end

    -- The group ID next, because the link buses are claimed AGAINST it, and
    -- still before /g_new is written, because a pool that cannot serve this
    -- chain should cost nothing at all -- not a group the bundle then frees.
    -- A `key` makes the chain persistent the way spawn_persistent does: the
    -- GROUP is what the key names, so set_persistent's /n_set reaches every
    -- stage (each ignores controls it lacks) and kill(key) frees them all.
    local group_id
    if cfg.key then
        local is_new
        group_id, is_new = sc:persistentID(cfg.key, true)
        if not is_new then
            printc("red", "[sc.lua] chain: key '" .. tostring(cfg.key)
                .. "' is already running (ID: " .. group_id .. ") -- not rebuilt.")
            return nil
        end
    else
        group_id = sc:nextID("chain")
    end
    local function release()
        sc:releaseNode(group_id)
        if cfg.key then sc:clearPersistentID(cfg.key) end
    end

    -- ONE BUS PER WRITER, not one per adjacent pair. A stage read by three
    -- others feeds all three off the one bus; a stage nothing reads (the end of
    -- a line, or a parallel leaf) needs none and gets no `out` from here -- a
    -- render stage's `out` is its destination bus, set by sc_lib.render{}.
    local bus_of = {}
    for i = 1, #stages do
        if writes[i] then
            local bus = sc:poolChainBusFor(group_id, "link" .. i)
            if not bus or bus < 0 then
                -- Hands back whatever earlier links already claimed, plus the
                -- ID. The manager warns too, but only ONCE per process, so by
                -- the second attempt its message has scrolled away and `chain`
                -- returning nil is the only symptom left -- which reads as the
                -- cue being wrong rather than the server never having said how
                -- wide its bus pool is. Said here once per module load, i.e.
                -- once per cue reload, which is the rate you actually want.
                warn_no_chain_pool()
                release()
                return nil
            end
            bus_of[i] = bus
        end
    end

    if not M.spawnGroup(output, {
        node_id = group_id,
        group   = cfg.group,
        before  = cfg.before,
        after   = cfg.after,
        action  = cfg.action,
    }) then
        release()
        return nil
    end

    local ids = {}
    for i, stage in ipairs(stages) do
        -- A shallow copy: `chain` adds two controls and the caller's table is
        -- theirs, not ours -- a cue that reuses one stage table per frame would
        -- otherwise accumulate a stale `in` from the previous chain.
        -- pairs covers the array part too, which is where a spliced
        -- legacy sc_lib.phrase() result lives.
        local args = {}
        for k, v in pairs(stage.args or {}) do args[k] = v end
        if bus_of[i] then args.out = bus_of[i] end
        if reads[i] then args["in"] = bus_of[reads[i]] end

        ids[i] = M.spawn(output, {
            def      = defs[i],
            args     = args,
            duration = stage.duration,
            group    = group_id,
            action   = 1,   -- tail, so a reader always lands after what it reads
        })
        if not ids[i] then
            -- A half-built chain is worse than none: the stages that did spawn
            -- would play unrouted, and nothing would ever free the group.
            printc("red", "[sc.lua] chain: stage " .. i .. " ("
                .. tostring(defs[i]) .. ") could not spawn -- freeing the chain.")
            output:add(prefix("/n_free"), group_id)
            release()
            return nil
        end

        -- One /n_mapa per mapped control, right after this stage's /s_new so
        -- the mapping lands in the same block the synth is created in.
        if maps[i] then
            for _, pair in ipairs(maps[i]) do
                local control, src = pair[1], pair[2]
                output:add(prefix("/n_mapa"), ids[i], control, bus_of[src])
            end
        end

        if stage.name then ids[stage.name] = ids[i] end
    end

    return group_id, ids
end

-- ---------------------------------------------------------------------------
-- The generated send map -- gain slots, buses and persistent node IDs
--
-- `sc_send_map.lua` is written into the project directory by the server on
-- every boot (ServerFramework.writeSendMap, from ~sends / ~renders / ~nodes /
-- ~decoders). It is the single source of truth for three things a cue needs
-- and cannot derive: the outAmpBuf slot order, each ~sends destination's bus
-- and width, and the node ID of every persistent fx.
--
-- SLOTS, not sends. A gain slot is a *rendering* named in ~renders (`encoded`,
-- `verbOut`). A destination has no slot of its own -- the speaker bus, the
-- B-format bus -- because the renderings writing to it each have one.
--
-- The order is not decorative: outAmpBuf is an array indexed by POSITION, so a
-- map one entry out of step turns a cue's reverb level into its delay level,
-- silently. Hence generated, never typed, and never guessed at -- there is no
-- fallback slot map here. A checkout whose server has not booted gets a
-- warning and an empty mix, not a plausible wrong one.
--
-- Printing the routing (which slot feeds which bus, as text or as a graph or
-- an SVG) is NOT here -- it is server-side, `~printRouting.()` /
-- `~printGraph.()` / `~writeRoutingGraph.()`. That data is already in memory
-- the moment ~sends/~renders/~nodes/~decoders are built; reconstructing it
-- here would only ever read what was true as of the last boot.
-- ---------------------------------------------------------------------------

local send_map = nil                -- nil = not looked up, false = unavailable

local function load_send_map()
    if send_map ~= nil then return send_map or nil end
    -- Cleared first so a map regenerated by a server boot is picked up on the
    -- next reload of this module, rather than pinned for the life of the app.
    package.loaded["sc_send_map"] = nil
    local ok, res = pcall(require, "sc_send_map")
    send_map = (ok and type(res) == "table" and res.sends) and res or false
    if not send_map then
        printc("yellow", "[sc.lua] no sc_send_map.lua on the package path -- "
            .. "a ~sends destination cannot be resolved to a bus. Boot the SC "
            .. "server to generate it.")
    end
    return send_map or nil
end

--- Overrides the generated send map. For tests, and for anything supplying the
--- table from somewhere other than the package path.
function M.set_send_map(tbl)
    send_map = tbl or false
end

--- The gain-slot levels a spawn's `outAmpBuf` takes: names in, a padded array
--- of levels out, indexed the way the server unrolled the buffer.
---
---     outAmpBuf = sc_lib.mix{ encoded = 1.0, reverb = 0.5 }
---
--- Every slot the caller does not name is 0.0, so a mix states the whole
--- routing of that voice rather than editing a previous one.
function M.mix(levels)
    local map = load_send_map()
    if not map then return {} end

    local padded = {}
    for i = 1, map.total_slots do padded[i] = 0.0 end

    for name, level in pairs(levels or {}) do
        local idx = map.slot_map[name]
        if idx then
            padded[idx] = level
        else
            printc("yellow", "[sc.lua] mix: unknown gain slot '" .. tostring(name)
                .. "' -- known: " .. table.concat(M.slot_names(), ", "))
        end
    end

    return padded
end

--- A generated ~stages render def, by name, or nil after saying why. The
--- map's `stages` section is what buildStages built. (Send defs are not in it:
--- they are generated from ~sends -- see M.send.)
local function stage_info(fn, def)
    local map = load_send_map()
    if not map then return nil end
    local info = (map.stages or {})[def]
    if not info or info.stage ~= "render" then
        local known = {}
        for name, st in pairs(map.stages or {}) do
            if st.stage == "render" then known[#known + 1] = name end
        end
        table.sort(known)
        printc("red", "[sc.lua] " .. fn .. ": '" .. tostring(def) .. "' is not a "
            .. "render stage in ~stages. Known: " .. table.concat(known, ", "))
        return nil
    end
    return info, map
end

-- A render stage at width N has N scalar controls `pos`, `pos2`, ... (not one
-- arrayed control, which an args table cannot spell). `pos` takes a number for
-- the first, or a table { a, b, ... } for as many as the def reads.
local function set_pos(args, pos)
    if type(pos) == "table" then
        for i, v in ipairs(pos) do
            args[i == 1 and "pos" or ("pos" .. i)] = v
        end
    elseif pos ~= nil then
        args.pos = pos
    end
end

--- A `render` stage for sc_lib.chain: places the stage it reads and writes it
--- to a ~sends destination. Gainless by design -- level is the source's amp, or
--- a send's -- so all it takes is where to write and where to place:
---
---     sc_lib.render{ def = "renderHoa3", to = "ambi", pos = 0.25 }
---
--- Leave out `to` when a later stage reads the placed signal instead (a send
--- into the B-format reverb: render{ def = "renderHoa1", name = "enc1" } then
--- send{ from = "enc1", to = "bRev", level = ... }).
---
--- `from` / `name` / `map` pass through to the chain stage as usual, so a
--- phrase stage can drive the position: `map = { pos = "panP" }`.
--- `pos` is a single number: at width N > 1 it sets channel 0's position only;
--- set the rest by mapping, until array args have a spelling here.
--- @return table a chain stage, or nil if `def`/`to` do not resolve
function M.render(cfg)
    cfg = cfg or {}
    local info, map = stage_info("render", cfg.def)
    if not info then return nil end

    -- No `to`: the render feeds a LATER stage (a send tapping the placed
    -- signal), so chain gives it a private bus -- which must be at least
    -- `out_chans` wide; the pool's width is the boot script's packChainBusPool.
    if cfg.to == nil then
        local args = {}
        set_pos(args, cfg.pos)
        return { def = cfg.def, name = cfg.name, from = cfg.from, map = cfg.map,
                 duration = cfg.duration, args = args }
    end

    local dest = nil
    for _, d in ipairs(map.sends) do
        if d.name == cfg.to then dest = d; break end
    end
    if not dest then
        local names = {}
        for _, d in ipairs(map.sends) do names[#names + 1] = d.name end
        printc("red", "[sc.lua] render: to = '" .. tostring(cfg.to)
            .. "' is not a ~sends destination. Known: " .. table.concat(names, ", "))
        return nil
    end
    if dest.chans ~= info.out_chans then
        printc("red", "[sc.lua] render: " .. cfg.def .. " writes " .. tostring(info.out_chans)
            .. " channels but '" .. dest.name .. "' is " .. tostring(dest.chans)
            .. " wide.")
        return nil
    end

    local args = { out = dest.bus }
    set_pos(args, cfg.pos)
    return { def = cfg.def, name = cfg.name, from = cfg.from, map = cfg.map,
             duration = cfg.duration, args = args }
end

--- Resolves a ~sends destination name to its map entry, or nil after a red
--- error listing the known names. `fn` names the caller in the message.
local function dest_of(map, fn, to)
    for _, d in ipairs(map.sends) do
        if d.name == to then return d end
    end
    local names = {}
    for _, d in ipairs(map.sends) do names[#names + 1] = d.name end
    printc("red", "[sc.lua] " .. fn .. ": to = '" .. tostring(to)
        .. "' is not a ~sends destination. Known: " .. table.concat(names, ", "))
    return nil
end

--- A `send` stage for sc_lib.chain: ONE plain node that copies the stage it
--- reads onto ONE ~sends destination at a level. Pre- or post-effect is just
--- where it sits; to feed two destinations, put two sends in the chain, both
--- reading the same source (`from`).
---
---     sc_lib.send{ from = "src", to = "reverb", level = 0.3 }
---
--- There is no def to name: the boot script's ~synths carries `send<W>` and
--- `sendDup<W>` (synths/send.scd, sendDup.scd), and chain picks `send<W>` when the stage this
--- one reads is exactly as wide as the destination, `sendDup<W>` when it is 1
--- wide and the destination W > 1. The source width comes from the map's
--- `out_widths`; `chans = N` says it when the map does not know it (a def with
--- no `out:` offer, or a send). Any other pairing is a red error, as is a
--- missing def (the error names the ~synths line to add).
--- `level` defaults to 0, which is silence.
--- @return table a chain stage, or nil if `to` does not resolve
function M.send(cfg)
    cfg = cfg or {}
    if cfg.def ~= nil or cfg.levels ~= nil then
        printc("red", "[sc.lua] send: `def=` / `levels=` are gone -- sends are "
            .. "the send/sendDup bodies, one stage per destination. Write "
            .. "sc_lib.send{ from = \"src\", to = \"<destination>\", level = 0.3 }, "
            .. "and one send{} per destination.")
        return nil
    end
    local map = load_send_map()
    if not map then return nil end
    local dest = dest_of(map, "send", cfg.to)
    if not dest then return nil end
    local args = { out = dest.bus, amp = cfg.level or 0 }
    return { def = nil, name = cfg.name, from = cfg.from, map = cfg.map,
             duration = cfg.duration, args = args, send_to = dest, chans = cfg.chans }
end

-- Fills in the def of every send stage in a chain, inW being `chans` or the
-- out_widths entry of the stage it reads: "send" .. inW when inW equals
-- dest.chans, "sendDup" .. dest.chans when inW is 1 and dest.chans > 1. The
-- def must be one the boot compiled (it has an out_widths entry).
-- Returns a table of defs by stage index, or nil after a red error. Runs
-- before anything is claimed. Assigned here, declared above M.chain.
finish_send_stages = function(stages, reads)
    local map = load_send_map()
    local defs = {}
    for i, stage in ipairs(stages) do
        if stage.send_to == nil then
            defs[i] = stage.def
        else
            local dest = stage.send_to
            local src = reads[i]
            local inW, srcdef
            if src == nil then
                printc("red", "[sc.lua] chain: stage " .. i .. " is a send with "
                    .. "no source -- a send reads the stage before it, or one "
                    .. "named by `from`.")
                return nil
            end
            srcdef = defs[src]
            inW = stage.chans
            if inW == nil then
                inW = map and map.out_widths and map.out_widths[srcdef]
            end
            if inW == nil then
                printc("red", "[sc.lua] chain: stage " .. i .. " is a send from '"
                    .. tostring(srcdef) .. "', whose output width is not known "
                    .. "(it offers no `out:`). Say it: send{ ..., chans = N }.")
                return nil
            end
            local name, line
            if inW == dest.chans then
                name = "send" .. inW
                line = '( name: \\' .. name .. ', def: \\send, inChans: ' .. inW .. ' )'
            elseif inW == 1 and dest.chans > 1 then
                name = "sendDup" .. dest.chans
                line = '( name: \\' .. name .. ', def: \\sendDup, inChans: '
                    .. dest.chans .. ' )'
            else
                printc("red", "[sc.lua] chain: stage " .. i .. " sends " .. inW
                    .. " channels to '" .. dest.name .. "' (" .. dest.chans
                    .. " wide) -- widths are incompatible: the source must be "
                    .. "exactly " .. dest.chans .. " wide, or 1.")
                return nil
            end
            if not (map and map.out_widths and map.out_widths[name] ~= nil) then
                printc("red", "[sc.lua] chain: stage " .. i .. " needs the def '"
                    .. name .. "', which the boot did not compile. Add " .. line
                    .. " to ~synths in the boot script.")
                return nil
            end
            defs[i] = name
        end
    end
    return defs
end

--- The gain-slot names, in outAmpBuf index order.
function M.slot_names()
    local map = load_send_map()
    if not map then return {} end

    local names = {}
    for name, idx in pairs(map.slot_map) do names[idx] = name end
    -- pairs() gives no order and a gap would leave a hole, so walk the count.
    local out = {}
    for i = 1, map.total_slots do out[#out + 1] = names[i] or "?" end
    return out
end

--- A persistent node declared in the boot script's ~nodes, by name:
--- `sc_lib.node("bformatReverb").id`. Also carries `def` and `reads`.
---
--- Throws on an unknown name, listing the known ones -- same guard as the boot
--- script's ~speakerArray/~sendNamed, and for the same reason: a nil `.id` here
--- surfaces much later as a /n_set that silently reaches nothing.
function M.node(name)
    local map = load_send_map()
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

-- ---------------------------------------------------------------------------
-- Input reads -- pointing a generic def at a ~sends destination
--
-- A SynthDef says how many sources it reads and how wide they are, never
-- which: `~synthInputWrapper.value(( streams: 1, chans: 2 ))` leaves an `in`
-- control (the bus) and a `gainSlot` control (an index into inAmpBuf) open, so
-- ONE compiled def can be several independent effects. A persistent node is
-- pointed by its ~nodes entry's `reads:`; a SPAWNED one is pointed from here.
--
-- Three values, and all three are needed or the voice is silent:
--
--   in         the destination's bus. Defaults to -1, "not connected", which
--              reads as silence rather than as hardware output 0.
--   gainSlot   the destination's position in ~sends -- inAmpBuf's index space,
--              which is NOT the gain-slot space sc_lib.mix{} builds for
--              outAmpBuf. Two different orders; using the wrong one lands the
--              level on another bus with no error.
--   inAmpBuf   the level vector itself, one entry per ~sends destination.
--
-- LEVELS ARE REQUIRED, not defaulted to 1.0. The server side says an unset
-- inAmpBuf is silence on purpose -- an all-ones default existed for one stage
-- and was removed, because a level belongs where the node is declared. This is
-- where a spawned reader is declared, so it says its level here.
-- ---------------------------------------------------------------------------

-- Destinations a spawned generic voice has actually read, THIS SESSION. Parked
-- on a global rather than in this module, deliberately: a cue load clears
-- package.loaded["lib.sc"], so module state resets every time a cue file is
-- saved -- and a session-observed record that forgets on every edit would
-- report nothing but false alarms.
_G.__sc_dynamic_reads = _G.__sc_dynamic_reads or {}

--- Records that a spawned voice was pointed at `dest_name`. Called by
--- M.dynamic_input, so every call site is covered without remembering to.
function M.mark_dynamic_read(dest_name)
    _G.__sc_dynamic_reads[dest_name] = (_G.__sc_dynamic_reads[dest_name] or 0) + 1
end

--- Prints which ~sends destinations a spawned generic voice has read this
--- session, and which none has.
---
--- SCOPED TO SPAWNED VOICES, and that is the whole of what it covers. A
--- destination read by a persistent fx is claimed in config -- a ~nodes entry's
--- `reads:`, a ~decoders `from:`, a ~hardware `from:` -- and validateReaders
--- checks all three at boot, structurally, in ServerFramework.scd. Those
--- destinations appear in the second list here and that is expected: this side
--- cannot see config, only spawns.
---
--- And it reports what was OBSERVED to run, never what is guaranteed to. A
--- destination read only by a cue branch that has not fired yet reads as
--- unused until it does -- a false alarm in the "unused" direction and never in
--- the other, so treat the second list as "worth a look", not as broken.
function M.report_unused_sends()
    local map = load_send_map()
    if not map then return end

    local read, unread = {}, {}
    for _, dest in ipairs(map.sends) do
        local n = _G.__sc_dynamic_reads[dest.name]
        if n then
            read[#read + 1] = dest.name .. " (" .. n .. ")"
        else
            unread[#unread + 1] = dest.name
        end
    end

    printc("green", "[sc.lua] read by a spawned voice this session: "
        .. (#read > 0 and table.concat(read, ", ") or "(none)"))
    printc("yellow", "[sc.lua] not read by any spawned voice: "
        .. (#unread > 0 and table.concat(unread, ", ") or "(none)")
        .. "\n         Expected for anything a ~nodes/~decoders/~hardware entry"
        .. " reads -- validateReaders covers those at boot.")
end

--- Resolves ~sends destination name(s) to the controls a generic-read def
--- leaves open, plus the inAmpBuf vector for the levels given. Splice into a
--- spawn's args the same way as the (legacy) sc_lib.phrase():
---
---     args = { sc_lib.dynamic_input("reverb", 1.0), drive = 4 }
---     args = { sc_lib.dynamic_input{ {"liveIn", 1.0}, {"reverb", 0.4} } }
---
--- The list form is for a def declaring `reads: 2` or more, and ITS ORDER IS
--- THE DEF'S: the first pair fills `in`/`gainSlot`, the second `in2`/
--- `gainSlot2`. How many a def takes is something the caller has to know, the
--- same way it has to know its `chans`. The def keeps those sources APART --
--- nothing sums them -- so the order is which one plays which part, not a mix:
--- the second entry above is a key, a modulator or a sidechain, and giving it a
--- level sets how hard it drives whatever it drives.
---
--- Returns an empty table on an unknown name, so a typo costs a silent voice
--- and a red line rather than a wrongly-routed one -- an `in` left at its -1
--- default reads silence.
function M.dynamic_input(spec, level)
    local pairs_in = spec
    if type(spec) == "string" then pairs_in = { { spec, level } } end
    if type(pairs_in) ~= "table" or #pairs_in == 0 then
        printc("red", "[sc.lua] dynamic_input: expected a destination name and "
            .. "a level, or a list of { name, level } pairs.")
        return {}
    end

    local map = load_send_map()
    if not map then return {} end

    local levels = {}
    for i = 1, #map.sends do levels[i] = 0.0 end

    local out = {}
    for i, entry in ipairs(pairs_in) do
        local name, lvl = entry[1], entry[2]
        local slot = nil
        for j, dest in ipairs(map.sends) do
            if dest.name == name then slot = j; break end
        end
        if not slot then
            local names = {}
            for _, dest in ipairs(map.sends) do names[#names + 1] = dest.name end
            printc("red", "[sc.lua] dynamic_input: '" .. tostring(name)
                .. "' is not a ~sends destination. Known: "
                .. table.concat(names, ", "))
            return {}
        end
        if type(lvl) ~= "number" then
            printc("red", "[sc.lua] dynamic_input: '" .. tostring(name)
                .. "' was given no level. An unset input gain is silence -- say "
                .. "what this should hear and how loud.")
            return {}
        end
        -- The def's controls: `in`/`gainSlot`, then `in2`/`gainSlot2`, ... and
        -- the slot is 0-based on the server (Index.kr into inAmpBuf) while
        -- `levels` is a 1-based Lua array of the same order.
        local in_ctl   = (i == 1) and "in" or ("in" .. i)
        local slot_ctl = (i == 1) and "gainSlot" or ("gainSlot" .. i)
        out[in_ctl] = map.sends[slot].bus
        out[slot_ctl] = slot - 1
        levels[slot] = lvl
        M.mark_dynamic_read(name)
    end

    out.inAmpBuf = levels
    return out
end

--[[
    USAGE EXAMPLES
    --------------

    -- Bind to `sc_lib`, NOT `sc`: the global `sc` is the C++/FFI manager that
    -- this module itself calls into (sc:nextID, sc:poolBufferFor). Shadowing it
    -- with the module breaks every function in here.
    local sc_lib = require("lib.sc")

    -- The SynthDef key is `def`. Passing `name` warns and is treated as `def`;
    -- passing neither falls back to SuperCollider's "default" synth.

    -- 1. Phrase params, LEGACY (in-def phrase controls; current bodies take
    --    plain controls, phrases come from chain stages). sc_lib.phrase(cfg) builds the
    --    shared clock (`dur`) plus every param in `params`, each a
    --    sc_lib.param(...) expanding to its real controls
    --    (<name>_offset/_scale/_interp and, with an envelope, _xBuf/_yBuf),
    --    the x table closed with an end mark and both halves written into the
    --    same bundle. Do not hand-write the xBuf/yBuf pair: see the notes
    --    above `Param` for what goes wrong if the x table is left open or the
    --    two halves arrive separately.
    --    The phrase() result goes in the ARRAY part of args, spliced together
    --    with plain scalar/buffer args -- see "Array-part splicing" above.
    sc_lib.spawn(output, {
        def = "sineSlider",
        args = {
            sc_lib.phrase{
                dur = 0.3,
                params = {
                    freq = sc_lib.param{ x = {0.0, 0.5}, y = {12500, 100} },
                    amp  = sc_lib.param{ {0, 0.7}, {0.5, 0.5}, {1.0, 0.0} },  -- pair list
                },
            },
            outAmpBuf = sc_lib.mix{ main = 1.0, reverb = 0.5 },
        }
    })

    -- 2. A Param's envelope is plain x/y arrays carrying lib.vector's
    --    metatable, so elementwise manipulation needs no extra API.
    local p = sc_lib.param(percEnvs.amp[0])   -- {x=..., y=...} loads directly
    p.env.y = p.env.y * 0.8

    -- 3. Curves are baked client-side; PhraseLib only interpolates linearly.
    local curved = sc_lib.param{ x = {0, 1}, y = {0, 1} }:resample(32, easing.inQuad)

    -- 4. Updating a live voice. Buffer args reuse the slot the node already
    --    owns, so this is one /b_setn per envelope, no new pool slot -- but a
    --    Param's offset/scale/interp are its own value, not a buffer pointer,
    --    so they are resent via /n_set every time regardless. A single param
    --    can still be sent directly under its `<name>Env` key, outside
    --    phrase(), when there is no driver to rebuild.
    sc_lib.set_persistent(output, {
        key  = "granu_7",
        args = { ampEnv = sc_lib.param{ x = {0, 1}, y = {1, 0} } }
    })

    -- 5. A plain table arg is still pooled, under its own name -- use this for
    --    vectors that are not breakpoint pairs (routing mixes, lookup tables).
    sc_lib.spawn(output, {
        def  = "granubuf",
        args = { outAmpBuf = sc_lib.mix{ main = 1, reverb = 0.25 } }
    })

    -- 6. Buffers larger than a pool slot (128 frames) still go through
    --    `buffers`, which allocates per node. Note /b_alloc is asynchronous.
    sc_lib.spawn(output, {
        def = "mySynth",
        duration = 1000,             -- Janitor backstop, in MILLISECONDS
        args = { freq = 440 },
        buffers = { wavetable = long_array }
    })

    -- 7. "Why is this silent." `describe` takes the same table as `spawn`, so
    --    there is no second copy of the def name to keep in sync. It prints
    --    where each param's value actually comes from and counts the ones that
    --    will be silent -- an unset phrase param reading the null buffer, or a
    --    forgotten outAmpBuf, which routes the voice nowhere at all.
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
    --    ~synthInputWrapper `linkIn: 1` -- a private chain bus, unconnected
    --    rather than `reads:` -- gets the usual `in`. Both default to -1, "not
    --    connected", which reads and writes as silence, so a stage spawned on
    --    its own to audition it does not arrive at hardware channel 0.
    local chain_id = sc_lib.chain(output, {
        group  = "source",
        stages = {
            { def = "noiseSynth",   args = { sc_lib.phrase{ dur = 2.0, ... } } },
            { def = "distortStage", args = { sc_lib.phrase{ dur = 0.4, ... } } },
        },
    })

    --    `from` names the earlier stage a stage reads, so one source can feed
    --    several effects in parallel -- off ONE bus, since In.ar does not
    --    consume one. Absent means the previous stage; `false` means none.
    sc_lib.chain(output, {
        stages = {
            { name = "src", def = "noiseSynth" },
            { def = "distortStage", from = "src", args = { ... } },
            { def = "distortStage", from = "src", args = { ... } },
        },
    })

    --    NOTHING FREES A CHAIN AUTOMATICALLY, exactly as with a persistent
    --    voice. Either kill the group -- which frees every stage in it -- or
    --    let one stage end it from the server: `sc_lib.done.freeGroup` on a
    --    stage whose def takes `doneAction` as a control takes the whole chain
    --    with it when that phrase finishes, which is how a chain's length can
    --    be a musical property rather than a timer on this side. `sc_lib.done`
    --    mirrors SuperCollider's Done class and throws on an unknown name,
    --    because `doneAction = nil` would quietly leave the chain running.
    sc_lib.kill(output, chain_id)

    --    A chain that could not be built returns nil and emits nothing --
    --    there is no half-built state to clean up. The reasons are an
    --    exhausted bus pool (raise the count in the boot script's
    --    packChainBusPool), an unresolvable before=/after=, or a stage whose
    --    buffers the pool could not serve.

    -- 10. Pointing a spawned effect at a ~sends destination. A def says how
    --     many sources it reads and how wide (`streams: 1, chans: 2`) and never
    --     which -- so the same compiled def is as many independent effects as
    --     you spawn, each on its own bus at its own level. `dynamic_input`
    --     fills the three controls that takes: `in`, `gainSlot` and inAmpBuf.
    sc_lib.spawn(output, {
        def  = "reverb",
        args = { sc_lib.dynamic_input("reverb", 1.0),
                 sc_lib.phrase{ dur = 4, params = { ... } } },
    })

    --     A def reading two sources takes them in ITS order -- first pair to
    --     `in`/`gainSlot`, second to `in2`/`gainSlot2` -- and keeps them apart:
    --     nothing sums them, so the order says which source plays which PART.
    --     Here the second is a key, not a second thing to hear, and its level
    --     is how hard it drives the ducking.
    sc_lib.dynamic_input{ {"reverb", 1.0}, {"liveIn", 0.4} }

    --     THE LEVEL IS REQUIRED. An unset input gain reads the zeroed null
    --     buffer, which is silence, and that is deliberate on the server side:
    --     a level belongs where the node is declared, and for a spawned reader
    --     that is here. A persistent one declares reads:/in: in ~nodes instead.
    --
    --     `report_unused_sends()` lists which destinations spawned voices have
    --     actually read this session -- the counterpart to validateReaders,
    --     which covers the config-declared readers at boot and cannot see a
    --     spawn. Session-observed, so a cue branch that has not fired yet reads
    --     as unused: "worth a look", not "broken".
    sc_lib.report_unused_sends()
]]

return M
