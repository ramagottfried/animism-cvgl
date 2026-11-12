-- lib.sc.args: turning a spawn's `args` table into what goes on the wire -- the
-- pooled-buffer writer, the generated synth_controls.lua manifest and the checks
-- made against it (unknown args, silent defaults), array-part splicing, describe,
-- and resolve_args/process_args. A table-valued arg is a pooled buffer, except
-- on a control the manifest records with channels > 1 (a SynthDef array
-- control), where it is an /n_setn of the values. Owns the manifest, the warn-once tables and the
-- node ID -> def map (node_defs). Loaded through the lib.sc facade; see
-- lua-lib/lib/sc.lua.

local M = {}

local sc_core = require("lib.sc.core")
local sc_phrase = require("lib.sc.phrase")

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
---@param count integer  pooled envelope-buffer slots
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

-- node ID -> SynthDef name, remembered at spawn so set (which is
-- given a key or a node_id, never a def) can be checked too.
--
-- Only persistent voices are tracked, because those are killed explicitly and
-- so can be un-tracked; a transient spawn self-frees on doneAction and would
-- leave an entry behind forever. Node IDs are recycled, so a stale entry could
-- mislabel a later node -- spawn() therefore clears any entry for an ID it is
-- handed. Lost on module reload, which just means checking resumes when the
-- next voice spawns.
---@type table<integer, string>
local node_defs = {}
M.node_defs = node_defs

-- group ID -> the linkFade node IDs of that chain, for sc_lib.release, which
-- addresses them (fadeGate 0) and never the group. Absent for a chain without
-- a linkFade (`fade = false`, unkeyed without fade), a spawn_persistent synth
-- and unknown IDs: release kills those. Set by chain, cleared with node_defs.
---@type table<integer, integer[]>
local fade_nodes = {}
M.fade_nodes = fade_nodes

-- group ID -> the stage node IDs chain returned for it (by position and by
-- name), so a second chain() call on a running key can hand them back instead
-- of leaving the cue without them. Same lifetime as fade_nodes.
---@type table<integer, table<integer|string, integer>>
local chain_stages = {}
M.chain_stages = chain_stages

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
    end
    return synth_controls or nil
end

--- The manifest, or nil when it is unavailable. For callers that read
--- defaults (lib.sc.chain's leak check).
---@return table<string, table>|nil
M.get_synth_controls = load_synth_controls

--- Whether `def` has a `gate` control: true/false from the manifest, nil when
--- the manifest or the def is missing from it (never guess on missing info).
---@param def any
---@return boolean|nil
function M.has_gate(def)
    local manifest = load_synth_controls()
    local spec = manifest and type(def) == "string" and manifest[def]
    if type(spec) ~= "table" then return nil end
    return spec.gate ~= nil
end

--- Overrides the generated manifest. For tests, and for anything that wants to
--- supply the table from somewhere other than the package path.
---@param tbl table<string, table>|nil  def -> control spec (the synth_controls.lua shape); nil marks it unavailable
function M.set_synth_controls(tbl)
    synth_controls = tbl or false
    warned_args = {}
    warned_defs = {}
    warned_unset = {}
    warned_collisions = {}
    for k in pairs(node_defs) do node_defs[k] = nil end   -- in place: lib.sc.nodes holds this table
    for k in pairs(fade_nodes) do fade_nodes[k] = nil end
    for k in pairs(chain_stages) do chain_stages[k] = nil end
end

--- Warns once per (def, arg) about arguments the SynthDef does not have.
--- Cheap enough to leave on: \~4ns per spawn, against an FFI call and a /b_setn
--- per buffer arg in the same function.
---@param def SynthDefName|string  def name, checked against the manifest from the last `~writeControls.()`
---@param arg_map table  the flat args about to be sent
local function check_args(def, arg_map)
    local all = load_synth_controls()
    if not all then return end
    -- The framework's own copy defs are not in the manifest; the chain checks
    -- their width against the send map's link_copy_widths (link_fade_widths for linkFade) before spawning one.
    if tostring(def):match("^linkCopy%d+$") or tostring(def):match("^linkFade%d+$") then return end

    local spec = all[def]
    if not spec then
        if not warned_defs[def] then
            warned_defs[def] = true
            printc("red", "[sc.lua] no SynthDef '" .. tostring(def)
                .. "' in synth_controls.lua -- misspelled, or not in ~synthDefs on the SC side.")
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
M.check_args = check_args

-- ---------------------------------------------------------------------------
-- Phrase-parameter completeness
--
-- `check_args` catches an argument name the SynthDef does not have. The other
-- half of the same problem is an argument the SynthDef DOES have and the cue
-- never sends -- which for a `phrase` def param is not "leave it alone",
-- it is an active value, arrived at through three defaults at once:
--
--   makeLookupParam(driver, offset, scale, xBuf, yBuf, ...)
--       value = PhraseLookup(phase, xBuf, yBuf, ...) * scale + offset
--
-- With `yBuf` left at its default of 0, the read hits buffer 0 -- the
-- 128-frame zeroed null buffer (ServerFramework `allocNullBuffer`) -- so the
-- buffer term is 0 and the parameter is pinned at `offset`'s default,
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
--                        sends neither `val` nor `offset` gets the
--                        null buffer, silently.
--
-- Reported at spawn only, never from `set`: `resolve_args` omits a
-- buffer arg whose pool slot is already claimed, so a live update legitimately
-- carries no yBuf. It is a spawn-time property anyway.
-- ---------------------------------------------------------------------------

--- The curve controls of the `phrase` def: ONE unprefixed family, so a Phrase
--- value expands to exactly these names (Phrase:expand) whatever its args key.
--- `xBuf`/`yBuf`/`cBuf`/`bezierBuf` are its buffers; `stepQueue` and the
--- `*Lag` pair are the def's, reachable as plain args (docs/score-to-sound.md
--- section 4.2) but reported on the family's line.
local FAMILY_BUFS = { "xBuf", "yBuf", "cBuf", "bezierBuf" }
local FAMILY_CONTROLS = { "offset", "offsetLag", "scale", "scaleLag", "xBuf", "yBuf",
    "cBuf", "bezierBuf", "interp", "stepQueue", "winOffset", "winScale" }

--- The curve family of a manifest spec, or nil. Recognised by the def having
--- BOTH `xBuf` and `yBuf` -- not by offset/scale, which a def like `scaleOffset`
--- has bare without being a phrase.
--- @return table|nil { offset = n, scale = n }  the defaults
local function phrase_family(spec)
    if not (spec.xBuf and spec.yBuf) then return nil end
    return {
        offset = spec.offset and spec.offset.default or 0,
        scale = spec.scale and spec.scale.default or 0,
    }
end

--- Throws when two Phrase values sit in one args table: every Phrase expands to
--- the same unprefixed controls, so the second would silently overwrite the first.
--- @param flat table  flatten_args output
--- @param def any  for the message
local function check_one_phrase(flat, def)
    local keys = {}
    for k, v in pairs(flat) do
        if sc_phrase.is_phrase(v) then keys[#keys + 1] = tostring(k) end
    end
    if #keys < 2 then return end
    table.sort(keys)
    error("[sc.lua] " .. tostring(def) .. ": two sc_lib.phrase values in one args table ('"
        .. keys[1] .. "' and '" .. keys[2] .. "') -- both expand to the same controls "
        .. "(offset/scale/xBuf/yBuf/...); a def has one curve", 0)
end

--- Buffer args that are NOT half of a phrase pair -- `bufPlayer`'s
--- `bufNum`, `granubuf`'s `envBuf`. Shared by the spawn warning and `describe`
--- so the two cannot disagree about what counts as one.
--- @return table sorted array of arg names
local function buffer_args(spec)
    local owned = {}
    if phrase_family(spec) then
        for _, name in ipairs(FAMILY_BUFS) do owned[name] = true end
    end
    local bufs = {}
    for name in pairs(spec) do
        if (name:match("[Bb]uf$") or name:match("[Bb]ufNum$")) and not owned[name] then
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
local function plain_args(spec, fam)
    local claimed = {}
    for _, name in ipairs(DRIVER_ARGS) do claimed[name] = true end
    for _, name in ipairs(buffer_args(spec)) do claimed[name] = true end
    if fam then
        for _, name in ipairs(FAMILY_CONTROLS) do claimed[name] = true end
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
---   a plain buffer    `bufPlayer`'s `bufNum` unsent reads zeros.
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
---@param def SynthDefName|string  def name, checked against the manifest from the last `~writeControls.()`
---@param arg_map table  the flat args about to be sent
---@param mapped? table<string, true>  controls the caller /n_mapa's right after
---                spawning (a chain's `to = "stage.control"`): set, not unsent
local function check_silent_defaults(def, arg_map, mapped)
    mapped = mapped or {}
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

    local fam = phrase_family(spec)
    if fam then
        local scale = arg_map.scale or fam.scale
        local offset = arg_map.offset or fam.offset
        local env = arg_map.yBuf or arg_map.bezierBuf

        if scale ~= 0 and not env and offset == 0 and not mapped.offset then
            once("val", "the curve is 0 for the whole phrase -- scale is "
                .. tostring(scale) .. " but no val was sent, so it reads the null "
                .. "buffer, and offset is 0. Send val = sc_lib.phrase{...}, or "
                .. "offset = <value>.")
        end
    end

    for _, name in ipairs(buffer_args(spec)) do
        if arg_map[name] == nil and not mapped[name] and spec[name].default == 0 then
            once(name, "'" .. name .. "' was not sent, so it reads buffer 0, the "
                .. "null buffer (all zeros). Send " .. name .. " = <bufnum>.")
        end
    end
end
M.check_silent_defaults = check_silent_defaults

-- ---------------------------------------------------------------------------
-- Array-part splicing
--
-- An `args` table may carry flat arg-maps in its ARRAY part (the legacy
-- `sc_lib.phrase(cfg)` helper, now deleted, was the original reason). A spawn
-- call combines such a sub-table with plain scalar/buffer args:
--
--     args = { { henonFreq_mode = 1 }, bufNum = ... }
--
-- `flatten_args` does the one pass this needs: splice every array-part
-- sub-table's keys in, then the string-keyed part of `args` itself, warning
-- (once per key, not per call -- this runs at frame rate) rather than
-- silently overwriting on a collision between sources. See
-- docs/phrase-param-design.md for why this replaced a standalone `merge()`.
-- `warned_collisions` is declared up near the other warned_* state (so
-- M.set_synth_controls's reset covers it too), not here.
-- ---------------------------------------------------------------------------

---@param args table|nil  scalar/buffer keys plus phrase tables in the array part
---@return table flat  string-keyed map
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
M.flatten_args = flatten_args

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
--- headings: the phrase def's curve family (`val`: offset/scale/xBuf/yBuf/...),
--- buffer args, plain controls, and the `[driver]` line. Nothing is filtered,
--- so an argument that does NOT appear is not in the manifest -- regenerate
--- with `~writeControls.()`.
---
--- Reads the generated manifest only. No server round-trip and no side effects
--- (it touches neither the buffer pool nor an output bundle), so it is safe to
--- call from `init` before a bundle exists -- but it therefore describes the
--- SynthDefs from the last `~writeControls.()`, not the running server.
---@param def SynthDefName|string|table  a def name, or the table you hand to spawn (then `args` is read from it)
---@param args? table  control args; ignored when `def` is a table (its `args` field is used)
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
    -- A bezier phrase's name, and whether it resolved: an unknown name
    -- refuses the spawn, and describe reports it rather than expanding it.
    local bezier, unloaded
    local flat_args = flatten_args(args)
    check_one_phrase(flat_args, def)
    for k, v in pairs(flat_args) do
        if sc_phrase.is_phrase(v) then
            bezier = v.bezier
            if v.bezier and not v:resolveBezier(k) then
                unloaded = true
                sent.offset, sent.scale = v.offset, v.scale
            else
                for arg_name, val in pairs(v:expand(k)) do sent[arg_name] = val end
            end
        else
            sent[k] = v
        end
    end

    local fam = phrase_family(spec)

    local problems = 0

    printc("cyan", "[sc.lua] " .. def .. " -- what this spawn will do")
    if fam then
        local scale = sent.scale or fam.scale
        local offset = sent.offset or fam.offset
        local env = sent.yBuf
        local color, how

        -- Scale is tested BEFORE the env, not after. `value = buffer * scale +
        -- offset`, so scale 0 discards the buffer term entirely -- an env sent
        -- alongside `scale = 0` is dead code that still costs a pool slot
        -- and a /b_setn, and reading the env first would report it as driving
        -- the param. That combination is easy to arrive at while narrowing a
        -- param down to a constant by ear, so it gets its own line.
        if scale == 0 then
            if env or bezier then
                color = "yellow"
                how = string.format("constant %s  -- %s sent but IGNORED (scale 0)",
                    tostring(offset), bezier and "bezier" or "env")
            else
                color = "dim"
                how = string.format("constant %s  (scale 0, buffer never read)", tostring(offset))
            end
        elseif bezier and unloaded then
            color = "red"
            problems = problems + 1
            how = string.format("bezier '%s' NOT LOADED  (no buffer by that name; spawn refuses it)",
                bezier)
        elseif bezier then
            color = "green"
            how = string.format("bezier '%s' (buf %s)  * %s + %s", bezier,
                tostring(sent.bezierBuf), tostring(scale), tostring(offset))
        elseif env then
            -- A Phrase's envelope, or a raw array written straight into the yBuf slot.
            local ys = (sc_phrase.is_phrase(env) and env.env and env.env.y) or (type(env) == "table" and env)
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

        printc(color, string.format("           %-16s %s", "val", how))
    end

    -- Buffer args that are NOT part of a phrase family. These are the other
    -- way a spawn goes silent while looking complete, and the reason is the
    -- same null buffer: leaving one at its default of 0 reads 128 zeroed
    -- frames. bufPlayer's `bufNum` is the example.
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
                name, " (reads zeros)"))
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
    for _, name in ipairs(plain_args(spec, fam)) do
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
    sc_core.set_buffer(output, buf_id, data)
    return buf_id, is_new
end

--- Resolves an args table into the flat scalar map that goes into /s_new or
--- /n_set, writing any buffer-valued args into pooled buffers on the way.
---
--- Buffer args are only included in the returned map when the slot was newly
--- claimed: after that the synth is already pointing at the right bufnum and
--- rewriting the contents is enough. That is what makes a per-frame update of
--- a plain buffer arg (`bufNum`, say) cost one /b_setn instead of a slot
--- plus an /n_set. A Phrase's offset/scale/interp are NOT buffer args -- they
--- are the param's own value, not a pointer -- so re-sending a Phrase always
--- resends them via /n_set alongside any rewritten envelope buffers. This is
--- deliberate, not something to "fix" by skipping unchanged values: it is a
--- handful of floats on a control already going out that tick, both sides are
--- lagged (`offsetLag`/`scaleLag`) so an unchanged value re-arriving is a
--- no-op sonically, and it is what makes a Phrase the single source of truth
--- for a param's whole state -- no more split-brain between an envelope and a
--- separately-tracked offset/scale that could silently disagree.
---
--- The third return value is false when a buffer-valued arg could not be
--- resolved -- the pool is unmapped (server not up yet) or exhausted. Callers
--- creating a NEW synth should skip it entirely in that case: a synth spawned
--- without its envelope buffers reads bufnum 0, the null buffer, so it is
--- silent anyway while still consuming a node ID.
---
--- The fourth return value is `arrays`, { [name] = {v1, ...} }: a plain table
--- given for a control the manifest says is an ARRAY control (`channels > 1`)
--- needs `def` (the fifth argument) to be recognised. It is not a buffer; the
--- caller sends it as `/n_setn node name count v1 ... vN`. Shorter than the
--- control's width sets the first N; longer is refused and dropped.
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param node_id integer  the node that owns any pooled buffers
---@param args table|nil
---@param target_map? table  filled and returned (default a new table)
---@param def? SynthDefName|string  needed to recognise array controls
---@return table target_map
---@return boolean has_args
---@return boolean buffers_ok
---@return table arrays  { [name] = number[] } for /n_setn
function M.resolve_args(output, node_id, args, target_map, def)
    target_map = target_map or {}
    local arrays = {}
    if not args then return target_map, false, true, arrays end

    local all = def and load_synth_controls()
    local spec = all and all[def]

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

    -- A Phrase's xBuf/yBuf landing on a slot this node ALREADY owns is an
    -- in-place rewrite under a running PhraseLookup, which re-reads the
    -- values live but caches the table's LENGTH -- so the same tick fires the
    -- def's shared `t_reload` (a .tr control, it resets itself), or a shorter
    -- or longer envelope keeps playing at the old length.
    local reload = false

    -- Plain tables pooled this call. A slot is reused and /b_setn overwrites
    -- only #table frames, so the frames past it still hold an earlier owner's
    -- values: a def that bounds its read with a `count` control (randomIndex,
    -- lookupTable) gets `count = #table` below.
    local pooled = {}

    check_one_phrase(flat, def)

    for k, v in pairs(flat) do
        if sc_phrase.is_phrase(v) and v.bezier and not v:resolveBezier(k) then
            -- An unloaded bezier refuses the spawn the way a failed pool write
            -- does, so the node ID and any slots already claimed are handed back.
            local _, why = v:resolveBezier(k)
            printc("red", "[sc.lua] " .. tostring(def) .. ": " .. why .. " -- not sent")
            buffers_ok = false
        elseif sc_phrase.is_phrase(v) then
            -- offset/scale/interp are scalars; xBuf/yBuf (only present when
            -- this Phrase has an envelope) are the pooled pair, into the same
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
            local width = spec and spec[k] and spec[k].channels
            if width and width > 1 then
                if #v > width then
                    printc("red", "[sc.lua] " .. tostring(def) .. "." .. tostring(k)
                        .. " is " .. width .. " wide but got " .. #v
                        .. " values -- dropped (the extra would write into the next control).")
                else
                    arrays[k] = v
                end
            else
                pool(k, v)
                pooled[#pooled + 1] = v
            end
        else
            target_map[k] = v
            has_args = true
        end
    end

    if reload then
        target_map.t_reload = 1
        has_args = true
    end

    -- Only with exactly one pooled table: with two, which length `count`
    -- means is not knowable here. An explicit `count` always wins (to use
    -- fewer entries than the table holds).
    if spec and spec.count and flat.count == nil and #pooled == 1 then
        target_map.count = #pooled[1]
        has_args = true
    end

    return target_map, has_args, buffers_ok, arrays
end

--- Back-compat shim for the old signature. Prefer M.resolve_args.
---@param osc_bundle cvgl.MapOSC  the bundle the OSC messages are added to
---@param args table|nil
---@param target_map? table
---@param node_id integer
---@return boolean has_args
function M.process_args(osc_bundle, args, target_map, node_id)
    local _, has_args = M.resolve_args(osc_bundle, node_id, args, target_map)
    return has_args
end

return M
