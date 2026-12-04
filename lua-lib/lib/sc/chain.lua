-- lib.sc.chain: chain(), several synths assembled into one unit inside a fresh
-- group, with the helpers that check a stage list and report an exhausted bus
-- pool. Loaded through the lib.sc facade; see lua-lib/lib/sc.lua.

local M = {}

local sc_core = require("lib.sc.core")
local sc_args = require("lib.sc.args")
local sc_nodes = require("lib.sc.nodes")
local sc_sends = require("lib.sc.sends")
local sc_phrase = require("lib.sc.phrase")

local prefix = sc_core.prefix
local resolve_to = sc_sends.resolve_to

local function contains(list, x)
    for _, v in ipairs(list) do
        if v == x then return true end
    end
    return false
end

--- Says why a chain could not get a bus, distinguishing the two cases -- they
--- look identical from the cue (chain returns nil) and have nothing in common
--- as fixes. `channels` 0 means the app has never been told the pool's geometry.
---
--- Module-level, so it fires once per `require`, and cues clear
--- package.loaded["lib.sc"]: one line per cue reload, not one per key
--- press, and it comes back when you re-save the cue to try again.
local warned_chain_pool = false
local function warn_no_chain_pool(key, width)
    if warned_chain_pool then return end
    warned_chain_pool = true

    local channels, in_use, largest = sc:chainBusPool()
    if channels > 0 then
        printc("red", "[sc.lua] chain: the chain bus pool cannot serve it: needs " .. width
            .. " ch for '" .. key .. "': " .. (channels - in_use) .. " of " .. channels
            .. " free, largest run " .. largest .. ". Raise serverOptions.numAudioBusChannels "
            .. "in the boot script, or free some chains: nothing frees one for you unless a "
            .. "stage carries sc_lib.done.freeGroup.")
    else
        printc("red", "[sc.lua] chain: the app has not been told the chain bus "
            .. "pool geometry, so no chain can be built. The boot script sends "
            .. "it as /sc/chainBusPool with /sc/reset, and again in answer to "
            .. "/getBuffers -- so reboot the SC server, or restart the app, "
            .. "whichever started first. If it persists, check that the boot "
            .. "script sets ~chainBusPool from ~serverFramework.packChainBusPool.")
    end
end

--- Warns about a chain that nothing can ever end. An unkeyed chain cannot be
--- killed from the cue, so unless a stage frees the group it plays forever and
--- holds its pooled buses -- which otherwise surfaces only much later as
--- "chain bus pool exhausted".
---
--- "Can end the chain", read from the generated synth_controls manifest so no
--- def is special-cased: the stage's effective doneAction (its arg, else the
--- manifest default) is 14 (sc_lib.done.freeGroup) -- the ONLY done action that
--- frees the enclosing group (13 freeAllInGroup frees the siblings and leaves
--- the group standing; 3-12 reach only neighbouring nodes) -- and, if the def
--- has a `loop` control, the effective loop is 0. Anything not a plain number
--- (a mapped control, a table) counts as "can end", as does a missing manifest
--- or a def missing from it: never warn on missing information.
---
--- Once per distinct def-list signature per process, so a cue that spawns the
--- same chain 100 times says it once.
local FREES_GROUP = { [14] = true }
local warned_leaks = {}
local warned_keyed_leaks = {}
local warned_unfaded = {}
-- A dangling `to` is warned about and dropped, not refused. A keyed chain is
-- re-planned on every call (before the "already running" check), so each distinct
-- message prints once per module load (cues reload the module).
local warned_dangling = {}
local function warn_dangling(msg)
    if warned_dangling[msg] then return end
    warned_dangling[msg] = true
    printc("yellow", "[sc.lua] chain: " .. msg)
end

--- A bezier phrase whose name is not loaded is a dangling connection: warned
--- (once per message), replaced by the same phrase without its bezier, and the
--- stage is built. Copies `t` before the first replacement, so a caller's table
--- (a spliced sub-table in the array part included) is never edited.
--- @return table  `t`, or a copy with the unloaded beziers dropped
local function drop_unloaded_beziers(t, i, def)
    local out = t
    for k, v in pairs(t) do
        if type(k) ~= "number" and sc_phrase.is_phrase(v) and v.bezier then
            local id, why = v:resolveBezier(k)
            if not id then
                warn_dangling("stage " .. i .. " (" .. tostring(def) .. "): " .. why
                    .. " That bezier is dropped; the rest of the chain is built.")
                if out == t then
                    out = {}
                    for k2, v2 in pairs(t) do out[k2] = v2 end
                end
                out[k] = v:withoutBezier()
            end
        end
    end
    return out
end

local function stage_can_end(stage, manifest)
    local spec = manifest[stage.def]
    if type(spec) ~= "table" then return true end
    local args = stage.args or {}
    local function eff(name)
        if args[name] ~= nil then return args[name] end
        local c = spec[name]
        return type(c) == "table" and c.default or nil
    end
    if spec.doneAction == nil then return false end
    local da = eff("doneAction")
    if type(da) ~= "number" then return true end
    if not FREES_GROUP[da] then return false end
    if spec.loop ~= nil then
        local lp = eff("loop")
        if type(lp) ~= "number" then return true end
        if lp ~= 0 then return false end
    end
    return true
end

-- The same check for a keyed chain. It can be killed, so it never plays forever;
-- but sc_lib.release needs a linkFade to fade it rather than hard-cut it. Warned
-- when nothing can fade or free it: `fade = false`, or nothing writes outside the
-- chain for a linkFade to carry -- unless a stage can end the group itself, by
-- its doneAction or through set(..., { gate = 0 }). A def with no manifest
-- entry stays silent.
local function warn_chain_leak(cfg, stages, fading)
    local manifest = sc_args.get_synth_controls()
    if not manifest then return end
    local keyed = cfg.key and true or false
    if keyed and fading then return end
    local defs = {}
    for _, st in ipairs(stages) do
        if st.def then
            if stage_can_end(st, manifest) then return end
            if keyed and sc_args.has_gate(st.def) ~= false then return end
            defs[#defs + 1] = tostring(st.def)
        end
    end
    local sig = table.concat(defs, ",")
    local warned = keyed and warned_keyed_leaks or warned_leaks
    if warned[sig] then return end
    warned[sig] = true
    if keyed then
        printc("yellow", "[sc.lua] keyed chain (" .. sig .. "): nothing can fade or free it, "
            .. "so sc_lib.release will hard-cut it via kill. Remove `fade = false` from the "
            .. "chain, or add an envADSR with doneAction = sc_lib.done.freeGroup.")
    else
        printc("yellow", "[sc.lua] chain (" .. sig .. "): no `key` and no stage can free the "
            .. "group, so this chain plays forever and holds its pooled buses. Give it a "
            .. "`key` (then sc_lib.kill / sc_lib.release it), or add a stage that frees "
            .. "the group: a phraseDriver with loop 0, envAR / envADSR / bufPlayer with "
            .. "doneAction = sc_lib.done.freeGroup, or a freeWhenSilent stage.")
    end
end

--- Splices nested lists out of a stage list, so a cue can write a group of
--- stages (a helper's return value, one voice of several) as one entry:
---     stages = { voices, sc_lib.bus("sum", { to = "lp" }), d.svf("lp", ...) }
--- An entry with `def` or `bus` is a stage or a named bus and is kept as it is;
--- any other table with an array part is a list, spliced in place, to any depth.
--- Nesting is only a way of writing: it names nothing and scopes nothing, so
--- stage names stay chain-wide. An empty list contributes nothing.
---
--- Not lib.table's flatten: that one stops at a nil, like ipairs. A nil here is
--- a helper that refused, and `#` / ipairs would drop every stage after it
--- without a word, so each list is walked to its real extent and a hole is
--- refused, naming where it is.
---@param stages SynthStageList
---@return (SynthStage|SynthChainBus)[]|nil flat  a new list, or nil after a red message
local function splice_stages(stages)
    local out = {}
    local function walk(list, path)
        local last = 0
        for k in pairs(list) do
            if type(k) == "number" and k > last then last = k end
        end
        for i = 1, last do
            local e = list[i]
            local here = path .. "[" .. i .. "]"
            if e == nil then
                printc("red", "[sc.lua] chain: " .. here .. " is nil (a helper refused it) -- not building.")
                return false
            end
            if type(e) ~= "table" then
                printc("red", "[sc.lua] chain: " .. here .. " is a " .. type(e)
                    .. ", not a stage table -- not building.")
                return false
            end
            if e.def == nil and e.bus == nil and (e[1] ~= nil or next(e) == nil) then
                if not walk(e, here) then return false end
            else
                out[#out + 1] = e
            end
        end
        return true
    end
    if not walk(stages, "stages") then return nil end
    return out
end

--- Works out every connection in a stage list: which bus each stage writes,
--- which input slots and controls each stage reads from which bus, and so which
--- buses must be allocated. Kept apart from `chain` so every way a stage list
--- can be malformed is refused in one place, before a node ID or a bus has been
--- claimed.
---
--- Every `to` target is a PATCH CABLE, and the WRITER declares it. A receiver
--- slot (a stage input, a mapped control, a named bus or a `~sends` bus) hears the
--- sum of every cable into it and nothing else. `to` is a string or a list; a
--- list is fan-out (every entry gets the whole output), and an empty list is the
--- same as no `to`. A `{ bus = "name", to = ... }` entry is a named summing
--- point: a writer whose output is the sum of its writers, with its own `to`.
--- Inlet or control: a bare "stage" feeds the signal the stage PROCESSES (its
--- `in`; mtof, phrase, lookupTable, a filter's audio). A source (phraseDriver,
--- granubuf, sawtooth) has no inlet; "stage.control" drives one of its
--- PARAMETERS, on any stage. A bare name into a stage with no inlet is refused,
--- listing the controls that can be mapped instead.
--- A target is one of:
---     "stage"          that stage's `in`
---     "stage.in<k>"    that stage's `in<k>` (`in` is the first)
---     "stage.control"  any other slot: /n_mapa of that control (1-wide writer,
---                      or a channel select, below)
---     "name"           a named bus, from a `{ bus = }` entry
---     "name"           a `~sends` bus (the `resolve_to` path)
--- Any of them may be prefixed "<k>->" (k 0-based): "1->voice.slide", "0->quant".
--- Only channel k of the writer goes down THAT cable, as a 1-wide signal; the
--- writer's other targets still get the whole output. Such a cable behaves as a
--- 1-wide writer whose signal sits at (the writer's bus + k): a lone one is read
--- in place (an `in` is set to bus + k, a map is /n_mapa'd from bus + k); where
--- the slot has other writers, or the target is a named or `~sends` bus, a
--- `linkCopy1` stage whose `in` is bus + k adds it on. A writer with channel
--- cables always writes its own bus (never one shared with another writer).
--- Refused: k >= the writer's width (when known), a malformed prefix, a cable
--- into a reader slot wider than 1, one slot named twice by one writer.
--- A name resolves as a stage, a named bus or a `~sends` bus; one name that is
--- more than one of those is refused rather than given a priority.
---
--- DANGLING connections are not refused, so a cue can be developed stepwise:
--- each is warned about (yellow, once per message) and dropped, and the rest of
--- the chain is built. A writer that loses every target is a stage with no `to`.
--- Dangling means: a target that is not declared, `stage.control` for a control
--- the def lacks, a named output key the def has no `<k>Out` for, and a
--- `{ bus = }` that has no `to` (none resolving) or that no stage names (the bus
--- goes, and so does each writer's target into it), and an
--- `sc_lib.phrase{ bezier = }` whose bezier is not loaded (dropped at spawn: the
--- stage plays without it, at its offset). Stage names
--- may not contain `.`. `inputs`, `from`, `map` and `inputs = false` no longer
--- exist and are refused, naming `to` on the writer.
---
--- NAMED OUTPUTS: a def may have more than the main `out`, a control `<k>Out`
--- (phraseDriver's `doneOut`, 1 at the end of a one-shot). A named key in `to`
--- routes it: `to = { "saw.freq", done = "fade.incr" }` -- the array part is `out`,
--- `done` is `doneOut`. Each is one more 1-wide writer with its own bus and
--- targets, under every rule here (fan-out list, stage inlet, map, named or
--- `~sends` bus; a `~sends` target goes through a copy, so `fade` applies). A key the
--- def has no `<k>Out` for is warned about and dropped, listing the def's `*Out` controls.
--- Writers with the same target set share one bus when no other writer reaches
--- any of those slots (every writer writes it, every slot reads it, no copy);
--- a lone fan-out writer is the one-member case. Otherwise:
--- Which bus, and when a copy appears (nodes-to-plan.md 3a in the SC repo):
---   * A writer with ONE target writes straight onto that target's bus.
---   * A writer with several targets gets its own bus. A target slot that has no
---     other writer reads that bus directly (plain fan-out, no extra stage).
---     A slot with other writers, and any `~sends` target, gets a COPY stage
---     ("linkCopy<W>", In.ar -> Out.ar, unity) that adds the writer's bus onto
---     the slot's bus, run immediately before the receiving stage.
---   * A slot with more than one writer has its own bus ("slot:<canon>"); the
---     single-target writers write it directly. A mapped control is a slot too,
---     so it maps to that bus.
---   * a -> { pan, eq } with b -> pan: a writes its own bus, eq reads it, b
---     writes pan's bus and one copy adds a's bus onto it. pan hears a+b, eq a.
--- Every writer (and every writer into a named bus) must come BEFORE each stage
--- it reaches, so list order is execution order and a feedback loop cannot be
--- written down.
--- @return table|nil plan -- nil after warning. plan.out[i] = bus key stage i
---         writes (nil if it writes none or writes a `~sends` bus), plan.send_to[i]
---         = the `~sends` name stage i writes when that is its only target,
---         plan.send_width[i] = that stage's width (nil: unknown),
---         plan.out_named[i][ctl] = the bus key stage i's `<k>Out` control writes,
---         plan.ins[i] = { {arg, key, off}, ... } (arg is `in` or `in<k>`, sorted;
---         off = a channel offset into the bus, for a cable read in place),
---         plan.maps[i] = { {control, key, off}, ... } sorted by control, plan.keys =
---         every bus key to allocate: "link<writer>" in list order, then
---         "slot:<target>" and "bus:<name>". plan.copies = { {src = key, dst =
---         key | send = `~sends` name, src_off = k and cable = true for a channel
---         cable, width = W, writer = stage, before = stage | after = stage}, ... } sorted for execution (copies into a named bus
---         first, then by writer); plan.before[i] / plan.after[i] = the copies
---         spawned just before / just after stage i.
local function resolve_stage_links(stages)
    local quiet = false     -- set during the bus-validity pre-pass: print nothing
    local function refuse(msg)
        if quiet then return end
        printc("red", "[sc.lua] chain: " .. msg)
    end
    -- A dangling connection: warn (once per message), drop it, build the rest.
    local function warn_drop(msg)
        if not quiet then warn_dangling(msg) end
    end

    local send_map = sc_sends.load_send_map()
    local send_names, send_list = {}, {}
    for _, d in ipairs(send_map and send_map.sends or {}) do
        send_names[d.name] = true
        send_list[#send_list + 1] = d.name
    end
    local def_controls = send_map and send_map.def_controls
    ---@return string[]?  stage j's def's controls, nil if unknown
    local function controls_of(j)
        return def_controls and def_controls[stages[j].def]
    end

    -- Entries are stages (nodes) or `{ bus = }` declarations (not nodes).
    local by_name, by_bus, bus_list, stage_list = {}, {}, {}, {}
    for i, entry in ipairs(stages) do
        if entry.bus ~= nil then
            if entry.def ~= nil then
                refuse("entry " .. i .. " has both `bus` and `def`. A `{ bus = }` "
                    .. "entry is not a node; a stage is `{ def = }`.")
                return nil
            end
            if type(entry.bus) ~= "string" or entry.bus == "" or entry.bus:find(".", 1, true) then
                refuse("entry " .. i .. " has bus = " .. tostring(entry.bus)
                    .. ". A bus name is a non-empty string without a `.`.")
                return nil
            end
            if by_bus[entry.bus] then
                refuse("two buses are called '" .. entry.bus .. "'.")
                return nil
            end
            by_bus[entry.bus] = i
            bus_list[#bus_list + 1] = entry.bus
        else
            stage_list[#stage_list + 1] = i
            if entry.name == "" then
                -- A placeholder: no `to` can reach it, so it builds as unnamed.
                warn_drop("stage " .. i .. " is called ''. Nothing can `to` an empty "
                    .. "name, so it is built unnamed; the rest of the chain is built.")
            elseif entry.name ~= nil then
                if type(entry.name) ~= "string" or entry.name:find(".", 1, true) then
                    refuse("stage " .. i .. " is called '" .. tostring(entry.name)
                        .. "'. A stage name is a string without a `.` (the dot "
                        .. "splits stage from slot in a `to`).")
                    return nil
                end
                if by_name[entry.name] then
                    refuse("two stages are called '" .. entry.name .. "'. A name is "
                        .. "how a `to` says which one it means, so it has to pick one.")
                    return nil
                end
                by_name[entry.name] = i
            end
        end
        if entry.from ~= nil then
            refuse("stage " .. i .. " has `from`, which is gone. Connections are "
                .. "declared on the WRITER: put `to = \"<this stage's name>\"` on "
                .. "the stage it reads.")
            return nil
        end
        if entry.inputs ~= nil then
            refuse("stage " .. i .. " has `inputs`"
                .. (entry.inputs == false and " = false" or "")
                .. ", which is gone. Connections are declared on the WRITER: put "
                .. "`to = \"<this stage's name>\"` (or \"name.in2\") on each stage "
                .. "it reads. A stage nothing writes `to` reads silence, so there "
                .. "is nothing to opt out of.")
            return nil
        end
        if entry.map ~= nil then
            refuse("stage " .. i .. " has `map`, which is gone. Declare it on the "
                .. "WRITER: put `to = \"<this stage's name>.<control>\"` on the "
                .. "stage that drives the control.")
            return nil
        end
    end

    for name in pairs(by_name) do
        if by_bus[name] then
            refuse("'" .. name .. "' is both a stage and a bus. A `to` could mean "
                .. "either, so rename one.")
            return nil
        end
    end
    for name in pairs(send_names) do
        if by_name[name] or by_bus[name] then
            refuse("'" .. name .. "' is both a ~sends bus and a "
                .. (by_name[name] and "stage" or "chain bus")
                .. " name. A `to` could mean either, so rename one.")
            return nil
        end
    end

    local function undeclared(i, raw)
        local stage_names = {}
        for _, j in ipairs(stage_list) do
            if stages[j].name then stage_names[#stage_names + 1] = stages[j].name end
        end
        warn_drop("entry " .. i .. " has to = '" .. raw .. "', which is not declared. "
            .. "Stages: " .. (#stage_names > 0 and table.concat(stage_names, ", ") or "none")
            .. ". Buses ({ bus = }): " .. (#bus_list > 0 and table.concat(bus_list, ", ") or "none")
            .. ". ~sends buses: " .. (send_map and table.concat(send_list, ", ")
                or "none -- no sc_send_map.lua, so no send can resolve")
            .. ". Check the spelling. That target is dropped; the rest of the "
            .. "chain is built.")
    end

    -- A bus that is dropped (no `to`, or nothing writes it); filled by the pre-pass.
    local dead_bus = {}

    -- One `to` entry -> { kind = "in"|"map"|"bus"|"send", canon = ... }; nil
    -- after a refusal (the chain is not built); false after a warning (a dangling
    -- target: just this one is dropped).
    local function resolve_target(i, raw0)
        -- An optional "<k>->" prefix picks channel k (0-based) of the writer.
        local raw, ch = raw0, nil
        if raw0:find("->", 1, true) then
            local k, rest = raw0:match("^(%d+)%->(.+)$")
            if not k or rest:find("->", 1, true) then
                refuse("entry " .. i .. " has to = '" .. raw0 .. "', a malformed channel "
                    .. "select. Write \"<k>->target\" with k a non-negative whole "
                    .. "number, 0-based: \"0->saw1.freq\", \"2->harm\".")
                return nil
            end
            ch, raw = tonumber(k), rest
        end
        if raw == "" then
            warn_drop("entry " .. i .. " has an empty to = ''. That target is "
                .. "dropped; the rest of the chain is built.")
            return false
        end
        local sname, slot = raw, nil
        if raw:find(".", 1, true) then
            sname, slot = raw:match("^([^.]+)%.([^.]+)$")
            if not sname then
                refuse("entry " .. i .. " has to = '" .. raw .. "', which is not "
                    .. "'stage' or 'stage.slot'.")
                return nil
            end
        end
        local j = by_name[sname]
        if j then
            slot = slot or "in"
            if slot == "in" or slot:match("^in%d+$") then
                local k = (slot == "in") and 1 or tonumber(slot:sub(3))
                if k == 1 and slot ~= "in" or k < 1 then
                    refuse("entry " .. i .. " has to = '" .. raw .. "'. The first "
                        .. "input is `in`; later ones are `in2`, `in3`, ...")
                    return nil
                end
                return { kind = "in", stage = j, k = k, arg = slot, ch = ch, raw = raw0,
                         canon = sname .. "." .. slot }
            end
            -- A control the def lacks would be a server-side FAILURE and nothing else.
            local names = controls_of(j)
            if names and not contains(names, slot) then
                warn_drop("entry " .. i .. " has to = '" .. raw .. "', but '"
                    .. tostring(stages[j].def) .. "' has no control '" .. slot
                    .. "'. It has: " .. table.concat(names, ", ")
                    .. ". That target is dropped; the rest of the chain is built.")
                return false
            end
            return { kind = "map", stage = j, control = slot, ch = ch, raw = raw0,
                     canon = sname .. "." .. slot }
        end
        if slot then
            if by_bus[sname] or send_names[sname] then
                refuse("entry " .. i .. " has to = '" .. raw .. "', but '" .. sname
                    .. "' is a bus, not a stage. Only a stage has slots.")
                return nil
            end
            undeclared(i, raw)
            return false
        end
        if by_bus[sname] then
            if dead_bus[sname] then
                warn_drop("entry " .. i .. " has to = '" .. raw .. "', but bus '" .. sname
                    .. "' is dropped (see its warning), so that target is dropped; the "
                    .. "rest of the chain is built.")
                return false
            end
            return { kind = "bus", name = sname, ch = ch, raw = raw0, canon = "bus:" .. sname }
        end
        if send_names[sname] then
            return { kind = "send", name = sname, ch = ch, raw = raw0, canon = "send:" .. sname }
        end
        undeclared(i, raw)
        return false
    end

    -- Every entry's targets. An ENTITY is a stage with a `to`, or a named bus
    -- (a virtual writer whose output is the sum of its writers). A SLOT is one
    -- receiver, keyed by canon ("pan.in", "s.freq", "send:ambi", "bus:harm"),
    -- with the entities that write into it, in list order.
    local ents, ent_of, slots, slot_list, named = {}, {}, {}, {}, {}
    for _, name in ipairs(bus_list) do
        named[name] = { bus = name, label = "bus '" .. name .. "'" }
    end
    local send_to = {}

    -- A stage's named outputs (`to = { "saw.freq", done = "fade.incr" }`): key k
    -- routes the def's `<k>Out` control, 1 wide. Each is one more writer, an
    -- entity of its own with `ctl` set.
    local function out_controls_of(j)       -- the def's `*Out` controls, or nil if unknown
        local names = controls_of(j)
        if not names then return nil end
        local outs = {}
        for _, c in ipairs(names) do
            if #c > 3 and c:sub(-3) == "Out" then outs[#outs + 1] = c end
        end
        return outs
    end
    -- Whether named key k routes an output, given the def's `*Out` controls:
    -- true; false when the def has no `<k>Out` (dangling: warned, dropped); nil
    -- when k cannot be an output key at all (refused).
    local function named_out(outs, k)
        if type(k) ~= "string" or k == "" or k == "out" then return nil end
        return not outs or contains(outs, k .. "Out")
    end

    -- Which buses are valid, before any wiring. A bus is dropped (with a warning)
    -- when none of its `to` targets resolve, or when no stage names it; the
    -- stages that did name it lose that target as it resolves. Whether a bus is
    -- valid never depends on another bus (a bus's `to` may not name a bus; that is
    -- refused later), so one pass is enough. resolve_target runs quiet here. A
    -- named output the main pass will drop does not count as a writer.
    do
        local has_to, targeted = {}, {}
        local function scan(i, v, is_bus)
            local list = type(v) == "string" and { v } or (type(v) == "table" and v or {})
            for _, raw in ipairs(list) do
                local t = type(raw) == "string" and resolve_target(i, raw)
                if t then
                    if is_bus then has_to[stages[i].bus] = true end
                    -- (a bus naming a bus is refused later)
                    if t.kind == "bus" then targeted[t.name] = true end
                end
            end
        end
        quiet = true
        for i, entry in ipairs(stages) do
            scan(i, entry.to, entry.bus ~= nil)
            if entry.bus == nil and type(entry.to) == "table" then
                local outs
                for k, v in pairs(entry.to) do
                    if type(k) ~= "number" then
                        outs = outs or out_controls_of(i) or false
                        if named_out(outs, k) then scan(i, v, false) end
                    end
                end
            end
        end
        quiet = false
        for _, name in ipairs(bus_list) do
            if not has_to[name] then
                dead_bus[name] = true
                warn_drop("bus '" .. name .. "' has no `to` that resolves, so nothing "
                    .. "reads it. The bus is dropped, and so is every writer's target "
                    .. "into it; the rest of the chain is built.")
            elseif not targeted[name] then
                dead_bus[name] = true
                warn_drop("bus '" .. name .. "' is written by no stage (check the "
                    .. "spelling of the `to` that should name it). The bus is dropped; "
                    .. "the rest of the chain is built.")
            end
        end
    end

    for i, entry in ipairs(stages) do
        local to = entry.to
        local named_keys = {}
        if entry.bus ~= nil and dead_bus[entry.bus] then goto continue end
        if type(to) == "table" then
            for k in pairs(to) do
                if type(k) ~= "number" then named_keys[#named_keys + 1] = k end
            end
            table.sort(named_keys, function(a, b) return tostring(a) < tostring(b) end)
        end
        if type(to) == "table" and #to == 0 then to = nil end   -- an empty list is no `to`
        if #named_keys > 0 then
            if entry.bus ~= nil then
                refuse("bus '" .. entry.bus .. "' has named keys in `to`. Only a "
                    .. "stage has named outputs.")
                return nil
            end
            local outs = out_controls_of(i)
            local kept = {}
            for _, k in ipairs(named_keys) do
                local ctl = tostring(k) .. "Out"
                local ok = named_out(outs, k)
                if not ok then
                    local msg = "stage " .. i .. " ('" .. tostring(entry.def) .. "') has to."
                        .. tostring(k) .. ", but the def has no output control '" .. ctl
                        .. "'. Its named outputs: "
                        .. ((outs and #outs > 0) and table.concat(outs, ", ") or "none") .. "."
                    if ok == nil then
                        refuse(msg)
                        return nil
                    end
                    warn_drop(msg .. " That output's targets are dropped; the rest of the "
                        .. "chain is built.")
                    goto next_key
                end
                if entry.args and entry.args[ctl] ~= nil then
                    refuse("stage " .. i .. " ('" .. tostring(entry.def) .. "') has both "
                        .. "to." .. k .. " and args." .. ctl .. " -- pick one.")
                    return nil
                end
                if type(entry.to[k]) ~= "string" and type(entry.to[k]) ~= "table" then
                    refuse("stage " .. i .. " has a malformed to." .. k .. ". It is a "
                        .. "string or a list of strings.")
                    return nil
                end
                kept[#kept + 1] = k
                ::next_key::
            end
            named_keys = kept
        end
        if to == nil and #named_keys == 0 then
            goto continue       -- no `to` (a bus with none is already dropped)
        end
        -- One writer's targets: the main `out` (ctl nil) or a named output.
        local function wire(list, ctl)
            local seen, res = {}, {}
            for _, raw in ipairs(list) do
                if type(raw) ~= "string" then
                    refuse("entry " .. i .. " has a `to` entry that is not a string ("
                        .. type(raw) .. ").")
                    return false
                end
                local t = resolve_target(i, raw)
                if t == nil then return false end
                if t then                   -- false: dangling, already warned and dropped
                    if seen[t.canon] then
                        refuse("entry " .. i .. " names '" .. raw .. "' twice in `to`"
                            .. ((t.ch or seen[t.canon].ch) and (" (one slot takes one cable "
                                .. "from a writer; to mix channels, give each its own "
                                .. "stage or a { bus = })") or "") .. ".")
                        return false
                    end
                    seen[t.canon] = t
                    res[#res + 1] = t
                end
            end

            if ctl == nil and entry.bus == nil and entry.args and entry.args.out ~= nil then
                refuse("stage " .. i .. " ('" .. tostring(entry.def) .. "') has both "
                    .. "to = '" .. table.concat(list, ", ") .. "' and args.out -- pick one.")
                return false
            end
            -- Every target dropped: this writer is a stage with no `to`.
            if #res == 0 then return true end

            local desc = table.concat(list, ", ")
            local ent
            if ctl then
                ent = { stage = i, ctl = ctl, width = 1, lkey = "link" .. i .. "_" .. ctl,
                        label = "stage " .. i .. " output '" .. ctl .. "'" }
            elseif entry.bus ~= nil then
                for _, t in ipairs(res) do
                    if t.kind == "send" or t.kind == "bus" then
                        refuse("bus '" .. entry.bus .. "' has to = " .. desc .. ". A bus "
                            .. "reaches stage inputs or controls only; route a mix to a "
                            .. "send or another bus through a stage (send<W>).")
                        return false
                    end
                end
                ent = named[entry.bus]
            else
                ent = { stage = i, label = "stage " .. i, lkey = "link" .. i }
                ent_of[i] = ent
            end
            -- A channel-selected entry is a CABLE: a 1-wide virtual writer whose
            -- signal sits at (source bus + k). `targets` holds the plain cables only.
            ent.targets, ent.cables = {}, {}
            ents[#ents + 1] = ent
            for _, t in ipairs(res) do
                local s = slots[t.canon]
                if not s then
                    s = { canon = t.canon, t = t, writers = {} }
                    slots[t.canon] = s
                    slot_list[#slot_list + 1] = s
                end
                if t.ch then
                    local c = { cable = true, src = ent, stage = ent.stage, ch = t.ch,
                                raw = t.raw, targets = { t }, label = ent.label }
                    ent.cables[#ent.cables + 1] = c
                    table.insert(s.writers, c)
                else
                    ent.targets[#ent.targets + 1] = t
                    table.insert(s.writers, ent)
                end
            end
            if entry.bus == nil and not ctl and #ent.targets == 1 and #ent.cables == 0
                and ent.targets[1].kind == "send" then
                send_to[i] = ent.targets[1].name
            end
            return true
        end
        if to ~= nil then
            if type(to) == "string" then
                if not wire({ to }) then return nil end
            elseif type(to) == "table" then
                if not wire(to) then return nil end
            else
                refuse("entry " .. i .. " has a malformed `to`. It is a "
                    .. "string or a list of strings.")
                return nil
            end
        end
        for _, k in ipairs(named_keys) do
            local v = entry.to[k]
            if not wire(type(v) == "string" and { v } or v, k .. "Out") then return nil end
        end
        ::continue::
    end

    -- Dropped buses are gone from here on (the pre-pass above warned).
    do
        local live = {}
        for _, name in ipairs(bus_list) do
            if not dead_bus[name] then live[#live + 1] = name end
        end
        bus_list = live
    end

    local out_w = send_map and send_map.out_widths or {}
    local in_w = send_map and send_map.in_widths or nil
    local function in_widths_of(j)
        local rws = in_w and in_w[stages[j].def]
        if type(rws) == "number" then rws = { rws } end
        return rws
    end

    -- The stages whose signal an entity carries, each with the width it
    -- contributes (nil: unknown). A cable contributes ONE channel, whatever its
    -- source writes; a named bus carries its writers' signals.
    local writers_of
    function writers_of(e)
        local out = {}
        if e.cable then
            for _, p in ipairs(writers_of(e.src)) do
                out[#out + 1] = { w = p.w, width = 1, cable = e }
            end
        elseif e.bus then
            for _, we in ipairs(slots["bus:" .. e.bus].writers) do
                for _, p in ipairs(writers_of(we)) do out[#out + 1] = p end
            end
        else
            out[1] = { w = e.stage, width = e.width or out_w[stages[e.stage].def] }
        end
        return out
    end
    local function width_of(e)
        for _, p in ipairs(writers_of(e)) do
            if p.width then return p.width end
        end
    end

    -- A channel the writer does not have would read another signal's channel.
    for _, e in ipairs(ents) do
        local sw = #e.cables > 0 and width_of(e)
        for _, c in ipairs(e.cables) do
            if sw and c.ch >= sw then
                refuse(e.label .. " has to = '" .. c.raw .. "', but it writes " .. sw
                    .. " channel(s), numbered 0 to " .. (sw - 1) .. ". Write \""
                    .. (sw - 1) .. "->...\" for the last one.")
                return nil
            end
        end
    end

    for _, s in ipairs(slot_list) do
        local t = s.t
        -- Every stage whose signal reaches this slot, through any writer.
        local srcs = {}
        for _, e in ipairs(s.writers) do
            for _, p in ipairs(writers_of(e)) do srcs[#srcs + 1] = p end
        end
        -- A chain bus carries one width: every writer into one slot must agree.
        -- Not a ~sends destination: each writer there is checked against the
        -- destination's own width on its own (narrower fills its first channels).
        local slot_w
        for _, p in ipairs(t.kind == "send" and {} or srcs) do
            local ww = p.width
            if ww then
                if slot_w and slot_w ~= ww then
                    refuse("'" .. t.canon .. "' is written by stages of different "
                        .. "widths (" .. slot_w .. " and " .. ww .. " channels). "
                        .. "Every writer into one slot must write the same width.")
                    return nil
                end
                slot_w = ww
            end
        end

        if t.kind == "map" then
            local a = stages[t.stage].args
            if a and a[t.control] ~= nil then
                refuse("'" .. t.canon .. "' is mapped, and '" .. t.control
                    .. "' is also a key in that stage's own args. That is "
                    .. "ambiguous -- the map would silently override the "
                    .. "value -- so pick one.")
                return nil
            end
        end

        if t.kind == "in" or t.kind == "map" then
            local r = t.stage
            -- Ordering: list order is execution order.
            for _, p in ipairs(srcs) do
                local w = p.w
                if w >= r then
                    refuse("stage " .. w .. " writes into '" .. t.canon .. "', but "
                        .. "stage " .. r .. " comes BEFORE it (or is it) and would "
                        .. "miss it. List order is execution order, so a feedback "
                        .. "loop cannot be written down: move stage " .. w
                        .. " above stage " .. r .. ".")
                    return nil
                end
            end

            if t.kind == "map" then
                -- /n_mapa maps one channel.
                for _, p in ipairs(srcs) do
                    local w, ww = p.w, p.width
                    if ww and ww ~= 1 then
                        refuse("stage " .. w .. " ('" .. tostring(stages[w].def)
                            .. "') writes " .. ww .. " channels, but '" .. t.canon
                            .. "' is a control map, which takes one. Pick the "
                            .. "channel with a prefix on the writer's `to`: \"0->"
                            .. t.canon .. "\" (channels are 0-based), or map from "
                            .. "a 1-wide stage.")
                        return nil
                    end
                end
            elseif in_w then
                -- A slot the receiver does not have would read nothing, forever.
                local rws = in_widths_of(r)
                if not rws and out_w[stages[r].def] == nil then
                    refuse("stage " .. r .. " ('" .. tostring(stages[r].def) .. "') is not a "
                        .. "built def: the send map lists no inputs or outputs for it. Add a "
                        .. "~synthDefs entry for it in the boot script and reboot.")
                    return nil
                end
                if not rws or t.k > #rws then
                    local msg = "stage " .. r .. " ('" .. tostring(stages[r].def) .. "') "
                        .. (rws and ("has " .. #rws .. " input(s)") or "has no input")
                        .. ", so '" .. t.canon .. "' does not exist."
                    -- No inlet at all: a bare name was meant as a control map.
                    -- List what can be mapped (bus controls are not params).
                    local names = controls_of(r)
                    if t.k == 1 and (not rws or #rws == 0) and names then
                        local ctl = {}
                        for _, c in ipairs(names) do
                            if c ~= "out" and not c:match("^in%d*$") then
                                ctl[#ctl + 1] = stages[r].name .. "." .. c
                            end
                        end
                        msg = msg .. " A bare name feeds a stage's inlet; to drive one of "
                            .. "its controls, map it: " .. table.concat(ctl, ", ") .. "."
                    end
                    refuse(msg)
                    return nil
                end
                -- A reader WIDER than its writer is fine: the key is sized to the
                -- reader and the channels nobody writes read as silence. On a
                -- cable (read in place at the writer's bus + k, so the extra
                -- channels are the writer's own) it would read another signal:
                -- refused. Narrower readers are fine (send4 takes the first 4 of 16).
                local rw = rws[t.k]
                for _, p in ipairs(srcs) do
                    local w, sw = p.w, p.width
                    if not (rw and sw and rw > sw) then
                        -- no wider than its writer (or a width is unknown)
                    elseif not p.cable then
                        sc_sends.note_narrow("chain: stage " .. w, stages[w].def,
                            "stage " .. r .. (t.k >= 2 and (".in" .. t.k) or ".in"), sw, rw)
                    else
                        local msg = "stage " .. r .. " ('" .. tostring(stages[r].def) .. "')"
                            .. ((t.k >= 2) and (" (input in" .. t.k .. ")") or "")
                            .. " reads " .. rw .. " channels but "
                        if p.cable then
                            msg = msg .. "'" .. p.cable.raw .. "' (from stage " .. w
                                .. ") is a channel-selected cable, which is 1 wide."
                        else
                            msg = msg .. "stage " .. w .. " ('" .. tostring(stages[w].def)
                                .. "') writes " .. sw .. "."
                        end
                        local sw_w = type(stages[r].def) == "string"
                            and stages[r].def:match("^send%a*(%d+)$")
                        if sw_w then
                            msg = msg .. " Use sendDup" .. sw_w .. " for a mono source, send"
                                .. sw_w .. " for a " .. sw_w .. "-wide one."
                        end
                        refuse(msg)
                        return nil
                    end
                end
            end
        end
    end

    -- --- Patch cables: which bus each writer writes and each slot reads ------
    -- Stages with the same target SET form a group. If every slot they reach is
    -- written by that whole group and nobody else (and none is a send or a named
    -- bus), the group shares one bus: every writer writes it, every slot reads it.
    do
        local gr, order = {}, {}
        for _, e in ipairs(ents) do
            -- A writer with channel cables keeps its own bus: the cable reads
            -- (bus + k), so the bus may not be summed with another writer's.
            if not e.bus and #e.targets > 0 and #e.cables == 0 then
                local canons, ok = {}, true
                for _, t in ipairs(e.targets) do
                    canons[#canons + 1] = t.canon
                    if t.kind ~= "in" and t.kind ~= "map" then ok = false end
                end
                table.sort(canons)
                local k = table.concat(canons, "|")
                if not gr[k] then gr[k] = { ok = ok, writers = {} }; order[#order + 1] = k end
                table.insert(gr[k].writers, e)
            end
        end
        for _, k in ipairs(order) do
            local g = gr[k]
            local shared = g.ok
            for _, t in ipairs(g.writers[1].targets) do
                if #slots[t.canon].writers ~= #g.writers then shared = false end
            end
            if shared then
                for _, e in ipairs(g.writers) do e.gkey = g.writers[1].lkey end
            end
        end
    end
    local function kb(e)                    -- an entity's own bus
        return e.gkey or (e.bus and ("bus:" .. e.bus)) or e.lkey
    end
    local slotbus, outkey
    function slotbus(s)                     -- the bus a receiver slot reads (nil: a send), and its channel offset
        if s.t.kind == "send" then return nil end
        if s.t.kind == "bus" then return outkey(named[s.t.name]) end
        -- A lone cable is read in place, at (its source's bus + k).
        if #s.writers == 1 and s.writers[1].cable then
            return kb(s.writers[1].src), s.writers[1].ch
        end
        local g = s.writers[1].gkey
        local same = g ~= nil
        for _, e in ipairs(s.writers) do if e.gkey ~= g then same = false end end
        if same or #s.writers == 1 then return kb(s.writers[1]) end
        return "slot:" .. s.canon
    end
    function outkey(e)                      -- the bus an entity (or its writers) writes
        if e.gkey then return e.gkey end
        -- A named output into a send has no `args.out`-style straight write: it
        -- gets its own bus and a copy, like a fan-out.
        if #e.targets == 1 and #e.cables == 0 then
            local s = slots[e.targets[1].canon]
            if s.t.kind == "send" then return e.ctl and kb(e) or nil end
            return slotbus(s)
        end
        return kb(e)
    end

    -- Width of a stage that writes a ~sends bus directly (no copy), for the
    -- linkFade that `fade` puts behind it; same sources as a copy's width.
    local send_width = {}
    for i in pairs(send_to) do
        send_width[i] = out_w[stages[i].def]
    end

    local plan = { out = {}, out_named = {}, send_to = send_to, send_width = send_width,
                   ins = {}, maps = {}, keys = {}, copies = {}, before = {}, after = {},
                   -- what `chain` sizes the buses from (nil in_widths_of: no send map)
                   out_w = send_map and out_w or nil, in_widths_of = in_w and in_widths_of or nil }
    local used = {}
    local function use(key)
        if key and not used[key] then
            used[key] = true
            plan.keys[#plan.keys + 1] = key
        end
        return key
    end
    for i = 1, #stages do
        local e = ent_of[i]
        if e then plan.out[i] = use(outkey(e)) end
    end
    for _, e in ipairs(ents) do
        if e.ctl then
            plan.out_named[e.stage] = plan.out_named[e.stage] or {}
            plan.out_named[e.stage][e.ctl] = use(outkey(e))
        end
    end
    for _, s in ipairs(slot_list) do
        local key, off = slotbus(s)
        use(key)
        local t = s.t
        if t.kind == "in" then
            plan.ins[t.stage] = plan.ins[t.stage] or {}
            table.insert(plan.ins[t.stage], { t.arg, key, off })
        elseif t.kind == "map" then
            plan.maps[t.stage] = plan.maps[t.stage] or {}
            table.insert(plan.maps[t.stage], { t.control, key, off })
        end
    end
    for _, name in ipairs(bus_list) do use(outkey(named[name])) end
    -- A writer with one target writes `out` there; a writer with several writes
    -- its own bus and the copies below move it where a slot has other writers.
    for _, e in ipairs(ents) do
        if (#e.targets > 1 or #e.cables > 0
                or (e.ctl and #e.targets == 1 and e.targets[1].kind == "send"))
            and not e.gkey then
            use(kb(e))
            local cands = {}                -- { copy =, t =, width = }
            local width = width_of(e)
            for _, t in ipairs(e.targets) do
                local s = slots[t.canon]
                local copy
                if t.kind == "send" then
                    copy = { src = kb(e), send = t.name, writer = e.stage, after = e.stage,
                             phase = 2 }
                elseif t.kind == "bus" then
                    -- A named bus is a summing point: always fed by a copy here.
                    copy = { src = kb(e), dst = slotbus(s), phase = 1 }
                elseif #s.writers > 1 then
                    copy = { src = kb(e), dst = slotbus(s), before = t.stage, phase = 2 }
                end
                if copy then
                    cands[#cands + 1] = { copy = copy, t = t, width = width }
                end
            end
            -- A channel cable is a 1-wide copy read at (writer bus + k), except
            -- into a slot it alone writes, which reads it in place (slotbus).
            for _, c in ipairs(e.cables) do
                local t = c.targets[1]
                local s = slots[t.canon]
                local copy
                if t.kind == "send" then
                    copy = { send = t.name, writer = e.stage, after = e.stage, phase = 2 }
                elseif t.kind == "bus" then
                    copy = { dst = slotbus(s), phase = 1 }
                elseif #s.writers > 1 then
                    copy = { dst = slotbus(s), before = t.stage, phase = 2 }
                end
                if copy then
                    copy.src, copy.src_off, copy.cable = kb(e), c.ch, true
                    cands[#cands + 1] = { copy = copy, t = t, width = 1 }
                end
            end
            for _, cd in ipairs(cands) do
                local copy, t = cd.copy, cd.t
                if t.kind == "bus" then
                    -- Before the first stage that reads the bus, by any cable.
                    local n = named[t.name]
                    local first
                    local function consider(tt)
                        if not first or tt.stage < first then first = tt.stage end
                    end
                    for _, nt in ipairs(n.targets) do consider(nt) end
                    for _, nc in ipairs(n.cables) do consider(nc.targets[1]) end
                    copy.before = first
                end
                copy.canon, copy.order = t.canon, e.stage or (#stages + 1)
                copy.width = cd.width
                if not copy.width then
                    refuse(e.label .. " needs a copy stage into '" .. t.canon
                        .. "' but its width is unknown (no send map entry for its "
                        .. "def).")
                    return nil
                end
                local lw = send_map and send_map.link_copy_widths
                if lw and not contains(lw, copy.width) then
                    refuse("a copy stage for " .. e.label .. " into '" .. t.canon
                        .. "' would be linkCopy" .. copy.width .. ", which the "
                        .. "SC server did not build (link_copy_widths: "
                        .. table.concat(lw, ", ") .. ").")
                    return nil
                end
                use(copy.src); use(copy.dst)
                plan.copies[#plan.copies + 1] = copy
            end
        end
    end
    -- A copy runs immediately before its receiver (after its writer, which the
    -- ordering check put earlier), or right after its writer for a send. Copies
    -- INTO a named bus (phase 1) precede copies out of it (phase 2).
    table.sort(plan.copies, function(a, b)
        if a.phase ~= b.phase then return a.phase < b.phase end
        if a.order ~= b.order then return a.order < b.order end
        return a.canon < b.canon
    end)
    for _, c in ipairs(plan.copies) do
        if c.before then
            plan.before[c.before] = plan.before[c.before] or {}
            table.insert(plan.before[c.before], c)
        else
            plan.after[c.after] = plan.after[c.after] or {}
            table.insert(plan.after[c.after], c)
        end
    end
    -- Sorted so the messages come out in a deterministic order regardless of
    -- Lua's table iteration order.
    for _, l in pairs(plan.ins) do table.sort(l, function(a, b) return a[1] < b[1] end) end
    for _, l in pairs(plan.maps) do table.sort(l, function(a, b) return a[1] < b[1] end) end
    return plan
end

-- sc_lib.chain: design notes. The hover doc is the `---` block below; this is
-- the why, kept in the source where it is read alongside the code.
--
-- Assembles several synths into one logical unit: source -> distortion ->
-- filter, each stage writing the next one's input through a private bus, all
-- of them inside one freshly-created group.
--
-- The group is what makes this one unit rather than N tracked voices. Freeing
-- it frees every stage; a stage whose phrase was built with `doneAction: 14`
-- (Done.freeGroup) frees it when that phrase ends, which is how a chain's
-- lifetime is decided by the audio graph rather than by Lua polling; and the
-- link buses are pooled against the GROUP, so they come back through the same
-- /n_end path a voice's buffers do, with nothing group-aware anywhere.
--
-- Stages are spawned to the TAIL of the group in list order, so a stage runs
-- after everything it reads and sees it in the same block. The buses come from
-- the pool the boot script declared (`~chainBusPool`, sent as /sc/chainBusPool),
-- each bus claimed at exactly its width (the widest use of its key, from the
-- send map); every stage's `\link chans:` must match its width.
--
-- EVERY `to` IS A PATCH CABLE, AND THE WRITER DECLARES IT. A stage's `to` says
-- where its output goes; the stage it names reads that bus through its `in`
-- control. A receiver hears the sum of every cable into it and nothing else.
-- A named bus (`{ bus = "harm", to = { ... } }`) is an optional summing point
-- with a name. One writer feeding several readers costs ONE bus and no extra
-- stage, because `In.ar` does not consume a bus:
--
--     stages = {
--         { name = "src", def = "noiseSynth", to = { "d1", "d2" } },   -- fan-out
--         { name = "d1",  def = "distSaturate" },                      -- both read
--         { name = "d2",  def = "distSaturate" },                      -- ...one bus
--     }
--
-- A `to` list is fan-out; nothing in it is positional. When a writer fans out
-- AND one of its targets also has another writer (or the target is a `~sends`
-- bus), the framework spawns a `linkCopy<W>` stage that adds the writer's bus
-- onto that slot's bus; it is in the group like any stage and is freed with it. A stage with no
-- `to` leaves its `out` at -1 (silence), and a stage nothing writes to reads
-- silence: there is no "previous stage" default.
--
-- MULTI-INPUT: the autotune chord chain. `voice` feeds three readers, a
-- tracker feeds a quantizer that fans out to three taps, each tap MAPS onto a
-- saw's `freq`, the three saws share the named bus `harm`, and `harm` is the
-- second input (`in2`) of both the cross-synth and the vocoder, whose first
-- input (`in`) is the voice:
--
--     stages = {
--         { name = "voice", def = "bufPlayer",  to = { "track", "xsynth", "vocoder" } },
--         { name = "track", def = "pitchTrack", to = "quant" },
--         { name = "quant", def = "pitchQuantizeBuf", to = { "tap1", "tap2", "tap3" } },
--         { name = "tap1",  def = "bufTap", to = "saw1.freq", args = { index = 0 } },
--         { name = "tap2",  def = "bufTap", to = "saw2.freq", args = { index = 1 } },
--         { name = "tap3",  def = "bufTap", to = "saw3.freq", args = { index = 2 } },
--         { name = "saw1",  def = "sawtooth", to = "harm" },
--         { name = "saw2",  def = "sawtooth", to = "harm" },
--         { name = "saw3",  def = "sawtooth", to = "harm" },
--         { bus  = "harm",  to = { "xsynth.in2", "vocoder.in2" } },
--         { name = "xsynth",  def = "fftCrossSynth", to = "xpan" },
--         { name = "vocoder", def = "moogVocoder",        to = "vpan" },
--         { name = "xpan", def = "renderHoa3", to = "ambi", args = { pos = -45 } },
--         { name = "vpan", def = "renderHoa3", to = "ambi", args = { pos = 45 } },
--     }
--
-- The wiring convention is two control names, and it is why nothing here needs
-- to know anything about a particular def: the writer's `out` (built by
-- `~synthOutputWrapper` for an `out:` or `link:` offer) and the reader's `in`
-- (`in2`, ... for a def with several inputs; built by `~synthInputWrapper` for a
-- numeric `in:`). A stage that names its own controls opts out of `chain` and
-- wires them by hand.
--
-- A source's own renderings still play. `chain` never touches a level -- those
-- are the cue's, per the rule that an instrument's choices stay at the call
-- site -- so chaining `noiseSynth` into a distortion and giving BOTH `encoded`
-- and `chainOut` a level is parallel dry/wet, not a series insert. Zero the
-- source's own slot for a true insert.
--
-- A map target, `to = "saw1.freq"`, connects the writer's bus to a plain
-- control via `/n_mapa` (audio-rate; the bus's channel 0), instead of that
-- control reading a constant or its own buffer -- for a control a def was not
-- written to read through `in`. The writer must be 1 wide, or the `to` picks one
-- channel of a wider one with "k->" (0-based): pitchTrack writes 6 analysis
-- channels, so `{ name = "track", def = "pitchTrack", to = { "0->saw1.freq" } }`
-- maps its channel 0 onto saw1's freq. A later `/n_set` of
-- that control UNMAPS it (scsynth resets the mapping when a control is set
-- directly): a feature, since a cue can always take a param back with a plain
-- set, and a trap, since it silently disconnects a phrase that was supposed to
-- keep driving it.
--
-- Full reference (the hover keeps the short form):
-- `output` (userdata) MapOSC bundle
-- `cfg` (table)
--    - stages (array, required): per entry, either a stage
--         { def=, args=, name=, to= } or a named bus { bus=, to= }.
--         `name` (string, optional, no `.`) is how a `to` refers to the stage.
--         `to` (string | list of strings, optional) is where the stage's output
--         goes; a list is always fan-out. Each entry is one of:
--             "quant"        that stage's `in`
--             "xsynth.in2"   that stage's `in2` (any `in<k>`; the first is `in`)
--             "saw1.freq"    /n_mapa onto that control (writer must be 1 wide)
--             "0->saw1.freq" any target may start "<k>->" (k 0-based): only channel
--                            k of the writer goes down that cable, as 1 channel.
--                            Lets a wide writer (pitchTrack's 6 channels) drive a
--                            control, or feed a 1-wide `in`; "1->a.x" and "a" can
--                            sit in one list. Refused: k past the writer's width,
--                            a bad prefix, a cable into a reader wider than 1.
--             "harm"         a named bus, declared by a `{ bus = "harm" }` entry
--             "ambi"         a `~sends` bus: the stage's `out` is written there,
--                            checked against the def's `out:` width
--         A name resolves as a stage, then a named bus, then a `~sends` bus; one
--         name that is two of those is refused; a name that is none is a
--         dangling target: warned about (listing the stages, buses and `~sends`
--         names) and dropped, the rest of the chain is built. So is
--         `stage.control` for a control the def lacks, and a named key the def
--         has no `<k>Out` for. A writer left with no target acts as if it had
--         no `to`.
--         A named key routes one of the def's other outputs (`<k>Out`), 1 wide:
--         `to = { "saw1.freq", done = "fade.incr" }` sends phraseDriver's `doneOut`
--         to `fade`'s `incr`. Same targets as above; the writer precedes its readers.
--         A stage with no `to` writes nothing (`out` stays -1).
--         Patch cables: any number of writers may `to` one slot (it hears
--         their sum), and a list may mix stages, named buses and `~sends` buses.
--         Buses are assigned so a copy stage appears only where needed (see
--         resolve_stage_links): a one-target writer writes its target's bus; a
--         fan-out writer owns a bus its sole-writer targets read directly; a
--         slot with other writers, or a `~sends` target, is fed by a `linkCopy<W>`
--         stage (W = the writer's width; refused if the send map's
--         link_copy_widths lacks it). A named bus is a summing point:
--             { name = "v1", def = "sine", to = "harm" }
--             { name = "v2", def = "sine", to = "harm" }
--             { bus = "harm", to = { "vocoder.in2" } }   -- a bus has `to` too
--         A bus's `to` reaches stage inputs and controls only (a send goes
--         through a send<W> stage); a bus nothing writes, or with no `to`, is
--         warned about and dropped (with each writer's target into it). Its position in the list does not matter.
--         Every writer must come BEFORE each stage it reaches (list order is
--         execution order, so feedback cannot be written down). Writing a slot
--         the receiver does not have (send map in_widths: `in3` on a two-input
--         def, `.in` on a source) is refused, and so is a reader wider than its
--         writer on a `k->` cable (a reader wider than its writer is otherwise
--         allowed, with a note: its bus is sized to the reader; narrower is fine).
--         `inputs`, `from` and `map` no longer exist; each is refused, naming
--         the `to` that replaces it on the writer.
--         `to` together with args.out, or a bad `~sends` `to`, refuses the whole
--         chain. Sends and pan bodies are ordinary stages:
--             { name = "src", def = "mono", to = { "snd", "pan" } }
--             { name = "snd", def = "send2", to = "reverbSend", args = { amp = 0.3 } }
--             { name = "pan", def = "renderVbapMain", to = "main", args = { pos = 0.25 } }
--    - fade (number or false, optional, seconds): a keyed chain fades by default
--         (0 s, a hard cut at release); an unkeyed one only when given a number.
--         Copies into a `~sends` bus become `linkFade<W>` (fadeTime = fade); stages
--         writing the same send directly share one extra pooled bus
--         ("fade:<send>") and one linkFade<W> (W = widest writer), spawned last.
--         release sends fadeGate 0 to each linkFade (fade, then free the group);
--         release(output, key, t) overrides the time. `fade = false` opts out.
--         Refused if the send map's link_fade_widths lacks a needed W.
--    - key (string, optional): register the group under this persistent key,
--         as spawn_persistent does -- set / kill then address the
--         whole chain. A key already running is not rebuilt (red message);
--         the running chain's group and stage ids are returned.
--    - group / before / after / action: where the chain's GROUP lands, exactly
--         as on spawn. Defaults to the voice group.
-- Returns group_id (int), stage_ids (table) -- indexed by position AND by any
--        `name` a stage was given (a `{ bus = }` entry has no id). nil if the
--        chain could not be built (a malformed stage list, an exhausted bus
--        pool, an unresolvable placement, a stage whose buffers could not be
--        served); nothing is left half-spawned in any of those cases.

--- Spawns several stages as ONE unit inside a fresh group. Each stage's `to`
--- patches its output into other stages, named buses or `~sends` buses through
--- private buses; freeing the group frees every stage (and returns its buses).
---
--- ```lua
--- sc_lib.chain(output, { key = "noise", stages = {
---     d.noiseSynth("src", {}, { to = { "d1", "d2" } }),      -- fan-out: one bus, two readers
---     d.distSaturate("d1", { drive = 4 }, { to = "snd" }),
---     d.distSaturate("d2", {}, { to = "snd" }),                 -- "snd" hears d1 + d2
---     d.sendDup2("snd", { amp = 0.5 }, { to = "mainPre" }),  -- mono onto the stereo bus
--- } })
--- ```
---
--- **`cfg`**
--- - `stages` (required): stage tables -- `{ name=, def=, args=, to= }`, or `d.<def>(name, args, opts)` --
---   (`to` may carry named outputs: `to = { "saw.freq", done = "fade.incr" }` routes `doneOut`)
---   and named buses `{ bus = "harm", to = { ... } }`. List order is execution order: a writer must
---   come before every stage it reaches. A nested list of stages is spliced in place (any depth), so
---   a helper can return several stages as one entry; nesting scopes nothing, names stay chain-wide.
---   A Lua table in a stage's `args` (`weightsBuf = { 1, 1, 8 }`, up to 128 values) is written into a
---   pooled buffer that stage owns and frees with it; a def with a `count` control gets `#table`
---   unless you pass one.
--- - `fade` (seconds or `false`, optional): keyed chains fade by default (0 s); `fade = t` sets the default
---   release time, `fade = false` opts out (no extra node or bus). An unkeyed chain fades only when given
---   a number. Every output the chain writes outside itself (a `~sends` bus) goes through 
---   `linkFade<W>` node, so `sc_lib.release(output, key)` fades the chain out over `fade` seconds and
---   then frees the group; `release(output, key, t)` overrides the time (0 is a hard cut, and may
---   click). `set(output, key, { fadeTime = x })` presets the time; release's `t` wins over it.
---   Cost is one node per send destination, plus one pooled bus when a stage writes the send directly
---   (stages writing the same send share it). It fades tails too -- for ring-out use a `freeWhenSilent`
---   stage instead. A stage with `args.out` is not faded.
--- - `key`: register the chain under a persistent key, so `set` / `kill` address the
---   whole chain. A key already running is not rebuilt: a red message, and the running chain's
---   ids are returned again. An unkeyed chain with no stage able to free
---   the group warns once (it would play forever and hold its buses); so does a keyed chain with
---   `fade = false` and nothing that can fade or free it.
---
--- **Ending a chain** -- nothing frees one automatically; pick an ending:
--- - timed: a `phraseDriver` with loop 0 (default), or `envAR` spawned with `gate = 1`, with
---   `doneAction = sc_lib.done.freeGroup`. An envelope with a doneAction must be started by `gate = 1`
---   in its spawn args: one not yet started when it is created frees the chain at once (scsynth).
--- - released: `envADSR` with gate = 1 and doneAction = freeGroup, ended with
---   `sc_lib.set(output, key, { gate = 0 })`: it releases, then frees (needs a `key`).
---   `sc_lib.release(output, key)` only drives the `fade` linkFade nodes, never `gate`
--- - sample end: `bufPlayer` with doneAction = freeGroup
--- - silence: a `freeWhenSilent` stage (frees the group once its inlet is quiet for `time`; lets tails ring out)
--- - hard: `sc_lib.kill(output, key)` (needs a `key`)
--- - `group` / `before` / `after` / `action`: where the chain's group lands, as for `spawn`.
---   Default: the voice group.
---
--- **`to`** -- a string or a list (a list is always fan-out). Each entry is one of:
--- - `"quant"` -- that stage's `in`
--- - `"xsynth.in2"` -- that stage's `in2` (any `in<k>`)
--- - `"saw1.freq"` -- maps the writer onto that control (`/n_mapa`; writer must be 1 wide).
---   A later plain set of that control unmaps it.
--- - `"0->saw1.freq"` -- prefix `<k>->` on any entry: only channel k (0-based) of the writer,
---   as 1 channel
--- - `"harm"` -- a named bus declared by a `{ bus = "harm" }` entry (a summing point)
--- - `"mainPre"` -- a `~sends` bus; checked against the def's `out:` width
---
--- A slot hears the sum of every cable into it. A stage with no `to` writes nothing. A name
--- that is two of stage / named bus / `~sends` bus is refused; one that is none of them is a
--- dangling target, warned about once and dropped (as are an unknown `stage.control`, an unknown
--- named output key, a bus with no `to` or no writer, and a phrase bezier that is not loaded)
--- while the rest of the chain is built.
---
--- Returns the group ID and the stage node IDs (by position and by `name`), or nil -- with
--- nothing left spawned -- if anything is refused. For a key already running: that chain's IDs.
---@param output cvgl.MapOSC  the bundle the OSC messages are added to
---@param cfg SynthChainCfg
---@return integer|nil group_id  nil if the chain could not be built
---@return table<integer|string, integer>|nil stage_ids  node IDs by position and by stage `name`
function M.chain(output, cfg)
    cfg = cfg or {}
    if type(cfg.stages) ~= "table" then
        printc("red", "[sc.lua] chain: needs stages = { {def=...}, {def=...} }")
        return nil
    end

    -- Nested lists are spliced flat first. That also refuses a nil hole: a
    -- helper that refused (returned nil) leaves one, and # may then stop short
    -- of it -- dropping every stage after it without a word.
    local stages = splice_stages(cfg.stages)
    if not stages then return nil end
    if #stages < 1 then
        printc("red", "[sc.lua] chain: needs stages = { {def=...}, {def=...} }")
        return nil
    end

    -- Refused before anything is claimed, so a typo costs nothing to recover.
    -- Wiring, ordering and width checks all live there.
    local plan = resolve_stage_links(stages)
    if not plan then return nil end

    -- `fade`: nil, false or seconds >= 0. A keyed chain fades by default (0 s)
    -- unless fade = false; an unkeyed one only when given a number.
    if cfg.fade ~= nil and cfg.fade ~= false
        and (type(cfg.fade) ~= "number" or cfg.fade < 0) then
        printc("red", "[sc.lua] chain: fade must be false or a number of seconds (>= 0), got "
            .. tostring(cfg.fade))
        return nil
    end
    local fade_time = cfg.fade or nil
    if fade_time == nil and cfg.key and cfg.fade ~= false then fade_time = 0 end
    -- Whether anything writes outside the chain, i.e. whether a linkFade would spawn.
    local writes_out = next(plan.send_to) ~= nil
    for _, c in ipairs(plan.copies) do
        if c.send then writes_out = true end
    end
    warn_chain_leak(cfg, stages, fade_time ~= nil and writes_out)

    -- A ~sends `to` resolved for every writer before anything is claimed: one
    -- bad destination refuses the whole chain.
    local to_out = {}
    for i, stage in ipairs(stages) do
        local dest = plan.send_to[i]
        if dest then
            local ok, bus = resolve_to("chain: stage " .. i, stage.def, dest, stage.args)
            if not ok then return nil end
            to_out[i] = bus
        end
    end
    -- A copy into a ~sends bus checks the writer's width against it the same way.
    for _, c in ipairs(plan.copies) do
        if c.send and c.cable then
            -- 1 channel: resolve_to would check the writer's own width instead.
            local dest
            for _, d in ipairs(sc_sends.load_send_map().sends) do
                if d.name == c.send then dest = d end
            end
            if dest.chans > 1 then
                sc_sends.note_narrow("chain: stage " .. c.writer, stages[c.writer].def,
                    dest.name, 1, dest.chans)
            end
            c.dst_bus = dest.bus
        elseif c.send then
            local ok, bus = resolve_to("chain: stage " .. c.writer, stages[c.writer].def,
                c.send, nil)
            if not ok then return nil end
            c.dst_bus = bus
        end
    end

    -- Fades: every write outside the chain goes through a linkFade<W>. Its widths
    -- are checked here, before anything is claimed. Stages that write the same
    -- send directly share one pooled bus and one linkFade, whose W is the widest
    -- of its writers. `fade_dests` lists those destinations in stage order.
    local fade_dests, fade_dest_of = {}, {}
    if fade_time ~= nil then
        local send_map = sc_sends.load_send_map()
        local fw = send_map and send_map.link_fade_widths
        local function check_fade(w, what)
            if not fw or contains(fw, w) then return true end
            printc("red", "[sc.lua] chain: " .. what .. " would be linkFade" .. w
                .. ", which the SC server did not build (link_fade_widths: "
                .. table.concat(fw, ", ") .. ").")
            return false
        end
        for i in ipairs(stages) do
            if to_out[i] then
                local w = plan.send_width[i]
                if not w then
                    printc("red", "[sc.lua] chain: stage " .. i .. " writes a send with fade "
                        .. "but its width is unknown (no send map entry for its def).")
                    return nil
                end
                local name = plan.send_to[i]
                local d = fade_dest_of[name]
                if not d then
                    d = { name = name, key = "fade:" .. name, w = w, out = to_out[i], stages = {} }
                    fade_dest_of[name] = d
                    fade_dests[#fade_dests + 1] = d
                elseif w > d.w then
                    d.w = w
                end
                d.stages[#d.stages + 1] = i
            end
        end
        for _, d in ipairs(fade_dests) do
            if not check_fade(d.w, "the fade for '" .. d.name .. "'") then return nil end
        end
        for _, c in ipairs(plan.copies) do
            if c.send and not check_fade(c.width, "the fade for a copy into '" .. c.send .. "'") then
                return nil
            end
        end
        for i, stage in ipairs(stages) do
            local d = stage.def
            if stage.bus == nil and stage.args and stage.args.out ~= nil and not warned_unfaded[d] then
                warned_unfaded[d] = true
                printc("yellow", "[sc.lua] chain: stage " .. i .. " (" .. tostring(d)
                    .. ") has args.out, so its output is not faded by `fade`.")
            end
        end
    end

    -- The width of every bus, before anything is claimed: the MAX over every
    -- use of its key (chain-bus-pool-plan.md section 8). A use whose width is
    -- unknown (a def the send map does not list, or no send map) refuses the
    -- chain: a guessed width that is too narrow is cross-talk into another voice.
    local width = {}
    do
        local function refuse_width(i)
            if not plan.out_w then
                printc("red", "[sc.lua] chain: no send map, so no bus width is known. Boot "
                    .. "the SC server (it writes the send map with the generated controls).")
            else
                printc("red", "[sc.lua] chain: stage " .. i .. " ('" .. tostring(stages[i].def)
                    .. "') has no width in the send map: not a ~synthDefs-built def, or the "
                    .. "send map predates it (reboot, or save its body).")
            end
        end
        local function widen(key, w)
            if w > (width[key] or 0) then width[key] = w end
        end
        for i in ipairs(stages) do
            local def = stages[i].def
            local key = plan.out[i]
            if key then
                local w = plan.out_w and plan.out_w[def]
                if not w then refuse_width(i); return nil end
                widen(key, w)
            end
            for _, k in pairs(plan.out_named[i] or {}) do widen(k, 1) end
            for _, e in ipairs(plan.ins[i] or {}) do
                local arg, k, off = e[1], e[2], e[3] or 0
                local rws = plan.in_widths_of and plan.in_widths_of(i)
                local w = rws and rws[arg == "in" and 1 or tonumber(arg:match("^in(%d+)$"))]
                if not w then refuse_width(i); return nil end
                widen(k, off + w)
            end
            for _, e in ipairs(plan.maps[i] or {}) do widen(e[2], (e[3] or 0) + 1) end
        end
        for _, c in ipairs(plan.copies) do
            if c.src then widen(c.src, (c.src_off or 0) + c.width) end
            if c.dst then widen(c.dst, c.width) end
        end
        for _, d in ipairs(fade_dests) do widen(d.key, d.w) end
    end

    -- The group ID next, because the link buses are claimed AGAINST it, and
    -- still before /g_new is written, because a pool that cannot serve this
    -- chain should cost nothing at all -- not a group the bundle then frees.
    -- A `key` makes the chain persistent the way spawn_persistent does: the
    -- GROUP is what the key names, so set's /n_set reaches every
    -- stage (each ignores controls it lacks) and kill(key) frees them all.
    local group_id
    if cfg.key then
        local is_new
        group_id, is_new = sc:persistentID(cfg.key, true)
        if group_id < 0 then return nil end   -- ID pool full: refused, key not registered
        if not is_new then
            -- As spawn_persistent does: say so, and hand back what is running,
            -- so a cue that assigns the result keeps its handles on the chain.
            printc("red", "[sc.lua] chain: key '" .. tostring(cfg.key)
                .. "' is already running (ID: " .. group_id .. ") -- not rebuilt.")
            return group_id, sc_args.chain_stages[group_id]
        end
    else
        group_id = sc:nextID("chain")
        if group_id < 0 then return nil end   -- ID pool full: refused
    end
    local function release()
        sc:releaseNode(group_id)
        if cfg.key then sc:clearPersistentID(cfg.key) end
    end

    -- One pooled bus per plan key (a fan-out writer's own bus, a slot with
    -- several writers, a named bus), not one per adjacent pair.
    -- A stage nothing reads (the end of a line, or a parallel leaf) needs none
    -- and gets no `out` from here -- a stage's `out` is its destination bus
    -- when it has a `to`.
    local bus_of = {}
    local function claim(key)
        local bus = sc:poolChainBusFor(group_id, key, width[key])
        if not bus or bus < 0 then
            -- Hands back whatever earlier links already claimed, plus the
            -- ID. The manager warns too, but only ONCE per process, so by
            -- the second attempt its message has scrolled away and `chain`
            -- returning nil is the only symptom left -- which reads as the
            -- cue being wrong rather than the server never having said how
            -- wide its bus pool is. Said here once per module load, i.e.
            -- once per cue reload, which is the rate you actually want.
            warn_no_chain_pool(key, width[key])
            release()
            return false
        end
        bus_of[key] = bus
        return true
    end
    for _, key in ipairs(plan.keys) do
        if not claim(key) then return nil end
    end
    -- Stages writing a send directly write one of these per destination instead;
    -- one linkFade (spawned after every stage) carries it on to the send.
    local fade_key = {}
    for _, d in ipairs(fade_dests) do
        if not claim(d.key) then return nil end
        for _, i in ipairs(d.stages) do fade_key[i] = d.key end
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
    -- A half-built chain is worse than none: the stages that did spawn would
    -- play unrouted, and nothing would ever free the group.
    local function abort(what)
        printc("red", "[sc.lua] chain: " .. what .. " could not spawn -- freeing the chain.")
        output:add(prefix("/n_free"), group_id)
        release()
        return nil
    end
    -- A copy stage adds one bus onto another: In.ar(in) -> Out.ar(out), unity.
    -- With `fade`, a copy into a ~sends bus is a linkFade<W> instead.
    local fade_ids = {}   -- every linkFade this chain spawned, for sc_lib.release
    local function spawn_copy(c)
        local fades = fade_time ~= nil and c.send ~= nil
        local def = (fades and "linkFade" or "linkCopy") .. c.width
        local id = sc_nodes.spawn(output, {
            def    = def,
            args   = { ["in"] = bus_of[c.src] + (c.src_off or 0),
                       out = c.dst_bus or bus_of[c.dst],
                       fadeTime = fades and fade_time or nil },
            group  = group_id,
            action = 1,
        })
        if not id then return abort("copy stage " .. def) end
        if fades then fade_ids[#fade_ids + 1] = id end
        return id
    end
    for i, stage in ipairs(stages) do
        if stage.bus ~= nil then goto continue end   -- a named bus is not a node

        for _, c in ipairs(plan.before[i] or {}) do
            if not spawn_copy(c) then return nil end
        end

        -- A shallow copy: `chain` adds controls and the caller's table is
        -- theirs, not ours -- a cue that reuses one stage table per frame would
        -- otherwise accumulate a stale `in` from the previous chain.
        -- pairs covers the array part too, which is where a spliced flat
        -- arg-map lives (see flatten_args in args.lua).
        local args = {}
        for k, v in pairs(stage.args or {}) do args[k] = v end
        for k, v in ipairs(args) do
            if type(v) == "table" then args[k] = drop_unloaded_beziers(v, i, stage.def) end
        end
        args = drop_unloaded_beziers(args, i, stage.def)
        if to_out[i] then args.out = to_out[i] end
        if fade_key[i] then args.out = bus_of[fade_key[i]] end
        if plan.out[i] then args.out = bus_of[plan.out[i]] end
        for ctl, key in pairs(plan.out_named[i] or {}) do args[ctl] = bus_of[key] end
        for _, pair in ipairs(plan.ins[i] or {}) do
            args[pair[1]] = bus_of[pair[2]] + (pair[3] or 0)
        end

        local mapped = {}
        for _, pair in ipairs(plan.maps[i] or {}) do mapped[pair[1]] = true end

        ids[i] = sc_nodes.spawn(output, {
            def      = stage.def,
            args     = args,
            mapped   = mapped,   -- the /n_mapa below sets these; not "unsent"
            group    = group_id,
            action   = 1,   -- tail, so a reader always lands after what it reads
        })
        if not ids[i] then
            return abort("stage " .. i .. " (" .. tostring(stage.def) .. ")")
        end

        -- One /n_mapa per mapped control, right after this stage's /s_new so
        -- the mapping lands in the same block the synth is created in.
        for _, pair in ipairs(plan.maps[i] or {}) do
            output:add(prefix("/n_mapa"), ids[i], pair[1], bus_of[pair[2]] + (pair[3] or 0))
        end

        if stage.name then ids[stage.name] = ids[i] end

        for _, c in ipairs(plan.after[i] or {}) do
            if not spawn_copy(c) then return nil end
        end
        ::continue::
    end

    -- One linkFade per send destination, after every stage so it follows all
    -- its writers.
    for _, d in ipairs(fade_dests) do
        local fid = sc_nodes.spawn(output, {
            def    = "linkFade" .. d.w,
            args   = { ["in"] = bus_of[d.key], out = d.out, fadeTime = fade_time },
            group  = group_id,
            action = 1,
        })
        if not fid then return abort("fade stage linkFade" .. d.w) end
        fade_ids[#fade_ids + 1] = fid
    end

    -- release addresses these ids only; no entry means kill.
    if #fade_ids > 0 then sc_args.fade_nodes[group_id] = fade_ids end
    if cfg.key then sc_args.chain_stages[group_id] = ids end

    return group_id, ids
end


--- A named summing point for a chain's `stages`, not a stage: `sc_lib.bus(name, opts?)`
--- returns `{ bus = name, to = opts.to }`. Stages reach it with `to = name`; it makes no
--- node. Sits beside the `d.<def>` constructors in a stage list.
---@param name string
---@param opts? SynthStageOpts
---@return SynthChainBus
function M.bus(name, opts)
    if type(name) ~= "string" then
        error(("sc_lib.bus: first argument is the bus name, got %s"):format(type(name)), 2)
    end
    ---@diagnostic disable-next-line: undefined-field  -- catching a misplaced name is the point
    if opts and (opts.name ~= nil or opts.bus ~= nil) then
        error(("sc_lib.bus(\"%s\", ...): name goes first, not in the options table"):format(name), 2)
    end
    local t = {}
    for k, v in pairs(opts or {}) do t[k] = v end
    t.bus = name
    return t
end

M._splice_stages = splice_stages               -- for servers/tests/lua/test_chain_plan.lua
M._resolve_stage_links = resolve_stage_links     -- for servers/tests/lua/test_chain_plan.lua

return M
