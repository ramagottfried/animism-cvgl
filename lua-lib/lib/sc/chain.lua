-- lib.sc.chain: chain(), several synths assembled into one unit inside a fresh
-- group, with the helpers that check a stage list and report an exhausted bus
-- pool. Loaded through the lib.sc facade; see lua-lib/lib/sc.lua.

local M = {}

local sc_core = require("lib.sc.core")
local sc_nodes = require("lib.sc.nodes")
local sc_sends = require("lib.sc.sends")

local prefix = sc_core.prefix
local resolve_to = sc_sends.resolve_to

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
--- `from` may also be a LIST, `from = { "voice", "harm" }`, for a def with
--- several inputs: the first source fills `in`, the second `in2`, and so on.
--- Each entry is a name or an index and each must be earlier. An empty list is
--- refused.
---
--- `map` is the same earlier-stage restriction applied to individual controls
--- instead of the stage's whole audio input: `map = { freq = "freqPhrase" }`
--- resolves "freqPhrase" exactly like `from` (name or index, must be earlier),
--- marks it as a writer so it gets a pooled bus, and returns the resolved
--- (control, source) pairs for `chain` to turn into `/n_mapa` messages. A
--- control named in both `map` and that stage's own `args` is refused --
--- ambiguous, since the map would silently override the value.
--- @return table|nil reads, table|nil writes, table|nil maps -- reads[i] =
---         the LIST of stage indices stage i reads (source k feeds control
---         `in` for k = 1, `in<k>` after; nil if it reads nothing), writes[j] = true if anything reads j (by `from` or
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
        local srcs
        if from == false then
            srcs = nil                     -- a second source: reads nothing
        elseif from == nil then
            srcs = (i > 1) and { i - 1 } or nil
        elseif type(from) == "table" then
            if #from < 1 then
                printc("red", "[sc.lua] chain: stage " .. i .. " has an empty "
                    .. "`from` list. Name the stages it reads, e.g. "
                    .. "from = { \"a\", \"b\" }, or use from = false for none.")
                return nil
            end
            srcs = {}
            for k, raw in ipairs(from) do
                local src = resolve_source(i, raw, "reads")
                if src == nil then return nil end
                srcs[k] = src
            end
        else
            local src = resolve_source(i, from, "reads")
            if src == nil then return nil end
            srcs = { src }
        end

        if srcs ~= nil then
            for _, src in ipairs(srcs) do
                if src < 1 or src >= i then
                    printc("red", "[sc.lua] chain: stage " .. i .. " reads stage "
                        .. tostring(src) .. ". A stage may only read one BEFORE it "
                        .. "-- that is what makes list order execution order, and "
                        .. "what makes a feedback loop impossible to write down.")
                    return nil
                end
                writes[src] = true
            end
            reads[i] = srcs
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
--         { def=, args=, duration=, name=, from=, map=, to= }.
--         `name` (string, optional) is how a later stage refers to this one.
--         `from` (string|int|table|false, optional) names the EARLIER stage this
--         one reads; absent = the previous stage, `false` = nothing (a second
--         source inside the same group). A table lists one source per input of
--         a multi-input def: source 1 fills `in`, source 2 `in2`, and so on,
--         and EACH entry must be earlier:
--             { def = "xsynth", from = { "voice", "harm" } }
--         An empty list is refused. So is a list (or single name) that gives a
--         def with the send map's input list too few or too many sources, since
--         an unfed `in2` would read silence. A stage that reads nothing
--         (`from = false`, or stage 1) is not checked.
--         `map` (table, optional): { control = source, ... } -- wires an
--         EARLIER stage's link bus straight onto a control via `/n_mapa`,
--         resolved the same way as `from` (name or index, must be earlier).
--         A control named in both `map` and `args` is refused.
--         `to` (string, optional): a ~sends destination; the stage writes its
--         `out` there (checked against the def's `out:` width). Sends and pan
--         bodies are ordinary stages:
--             { def = "send2", from = "src", to = "reverbSend", args = { amp = 0.3 } }
--             { def = "renderVbapMain", from = "src", to = "main", args = { pos = 0.25 } }
--         A bad `to`, or `to` plus args.out, refuses the whole chain.
--         So does a stage that reads more channels than its source writes
--         (send map in_widths vs out_widths, checked per input); reading
--         fewer is fine.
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

function M.chain(output, cfg)
    cfg = cfg or {}
    local stages = cfg.stages
    if type(stages) ~= "table" or #stages < 1 then
        printc("red", "[sc.lua] chain: needs stages = { {def=...}, {def=...} }")
        return nil
    end

    -- A helper that refused (returned nil) leaves a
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

    -- `to` resolved for every stage before anything is claimed: one bad
    -- destination refuses the whole chain.
    -- A stage another stage reads writes to its private link bus, and a def
    -- has ONE `out` -- so `to` on it would be dropped without a sound. A ~sends
    -- bus is a shared mix, so the reader cannot take it from there either.
    local to_out = {}
    for i, stage in ipairs(stages) do
        if stage.to ~= nil and writes[i] then
            printc("red", "[sc.lua] chain: stage " .. i .. " ('" .. tostring(stage.def)
                .. "') has to = '" .. tostring(stage.to) .. "' but a later stage reads "
                .. "it, so its `out` is the link bus. Drop the `to` and add a send: "
                .. "{ def = \"send<W>\", from = \"" .. tostring(stage.name or i)
                .. "\", to = \"" .. tostring(stage.to) .. "\", args = { amp = 1 } }.")
            return nil
        end
        local ok, bus = resolve_to("chain: stage " .. i, stage.def, stage.to, stage.args)
        if not ok then return nil end
        to_out[i] = bus
    end

    -- A reader WIDER than its source reads channels nothing writes; narrower is
    -- fine (send4 takes the first 4 of a 16ch source). Widths come from the send
    -- map; a def missing from it, or no map at all, is not checked. in_widths is
    -- one width per input (`in`, `in2`, ...), and source k feeds input k.
    local map = sc_sends.load_send_map()
    if map then
        local out_w, in_w = map.out_widths or {}, map.in_widths or {}
        for i = 1, #stages do
            local srcs = reads[i]
            local rws = in_w[stages[i].def]
            if type(rws) == "number" then rws = { rws } end
            if rws and srcs then
                if #rws ~= #srcs then
                    printc("red", "[sc.lua] chain: stage " .. i .. " ('"
                        .. tostring(stages[i].def) .. "') has " .. #rws
                        .. " input(s) but was given " .. #srcs .. " source(s). "
                        .. "Every input needs a source, or the extra ones read "
                        .. "silence: name one per input, e.g. from = { \"a\", \"b\" }.")
                    return nil
                end
                for k, src in ipairs(srcs) do
                    local rw, sw = rws[k], out_w[stages[src].def]
                    if rw and sw and rw > sw then
                        local inname = (k >= 2) and (" (input in" .. k .. ")") or ""
                        local msg = "[sc.lua] chain: stage " .. i .. " ('" .. tostring(stages[i].def)
                            .. "')" .. inname .. " reads " .. rw .. " channels but stage " .. src .. " ('"
                            .. tostring(stages[src].def) .. "') writes " .. sw .. "."
                        local w = type(stages[i].def) == "string" and stages[i].def:match("^send%a*(%d+)$")
                        if w then
                            msg = msg .. " Use sendDup" .. w .. " for a mono source, send"
                                .. w .. " for a " .. w .. "-wide one."
                        end
                        printc("red", msg)
                        return nil
                    end
                end
            end
        end
    end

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
    -- stage's `out` is its destination bus when it has a `to`.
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

    if not sc_nodes.spawnGroup(output, {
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
        if to_out[i] then args.out = to_out[i] end
        if bus_of[i] then args.out = bus_of[i] end
        if reads[i] then
            for k, src in ipairs(reads[i]) do
                args[k == 1 and "in" or ("in" .. k)] = bus_of[src]
            end
        end

        ids[i] = sc_nodes.spawn(output, {
            def      = stage.def,
            args     = args,
            duration = stage.duration,
            group    = group_id,
            action   = 1,   -- tail, so a reader always lands after what it reads
        })
        if not ids[i] then
            -- A half-built chain is worse than none: the stages that did spawn
            -- would play unrouted, and nothing would ever free the group.
            printc("red", "[sc.lua] chain: stage " .. i .. " ("
                .. tostring(stage.def) .. ") could not spawn -- freeing the chain.")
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

return M
