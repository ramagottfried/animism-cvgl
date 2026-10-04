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

--- Works out every connection in a stage list: which bus each stage writes,
--- which input slots and controls each stage reads from which bus, and so which
--- buses must be allocated. Kept apart from `chain` so every way a stage list
--- can be malformed is refused in one place, before a node ID or a bus has been
--- claimed.
---
--- Every connection is a BUS, and the WRITER declares it with `to`. A stage-to-
--- stage `to` is a bus that belongs to the writer; a `{ bus = "name", to = ... }`
--- entry is the same kind of bus with a name, so several writers can share it.
--- `to` is a string or a list; a list is always fan-out (every entry gets the
--- whole output), and an empty list is the same as no `to`. A target is one of:
---     "stage"          that stage's `in`
---     "stage.in<k>"    that stage's `in<k>` (`in` is the first)
---     "stage.control"  any other slot: /n_mapa of that control (1-wide writer)
---     "name"           a named bus, from a `{ bus = }` entry
---     "name"           a ~sends bus (the `resolve_to` path)
--- A name resolves as a stage, a named bus or a ~sends bus; one name that is
--- more than one of those is refused rather than given a priority. Stage names
--- may not contain `.`. `inputs`, `from`, `map` and `inputs = false` no longer
--- exist and are refused, naming `to` on the writer.
---
--- One writer, one bus: a list may not mix a ~sends bus or a named bus with
--- anything else, and all of a writer's stage-slot targets share one fresh bus.
--- Two writers into one slot are allowed only when their whole `to` lists are
--- identical as sets (they then share a bus and `Out` sums them); otherwise use
--- a `{ bus = }` entry. Every writer (and every writer into a named bus) must
--- come BEFORE each stage it reaches, so list order is execution order and a
--- feedback loop cannot be written down.
--- @return table|nil plan -- nil after warning. plan.out[i] = bus key stage i
---         writes (nil if it writes none or writes a ~sends bus), plan.send_to[i]
---         = the ~sends name stage i writes, plan.ins[i] = { {arg, key}, ... }
---         (arg is `in` or `in<k>`, sorted), plan.maps[i] = { {control, key}, ... }
---         sorted by control, plan.keys = every bus key to allocate, links
---         ("link<first writer>") in list order then named buses ("bus:<name>").
local function resolve_stage_links(stages)
    local function refuse(msg)
        printc("red", "[sc.lua] chain: " .. msg)
    end

    local send_map = sc_sends.load_send_map()
    local send_names, send_list = {}, {}
    for _, d in ipairs(send_map and send_map.sends or {}) do
        send_names[d.name] = true
        send_list[#send_list + 1] = d.name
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
            if entry.name ~= nil then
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
        refuse("entry " .. i .. " has to = '" .. raw .. "', which is not declared. "
            .. "Stages: " .. (#stage_names > 0 and table.concat(stage_names, ", ") or "none")
            .. ". Buses ({ bus = }): " .. (#bus_list > 0 and table.concat(bus_list, ", ") or "none")
            .. ". ~sends buses: " .. (send_map and table.concat(send_list, ", ")
                or "none -- no sc_send_map.lua, so no send can resolve")
            .. ". Check the spelling.")
    end

    -- One `to` entry -> { kind = "in"|"map"|"bus"|"send", canon = ... }, or nil
    -- after a warning.
    local function resolve_target(i, raw)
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
                return { kind = "in", stage = j, k = k, arg = slot,
                         canon = sname .. "." .. slot }
            end
            return { kind = "map", stage = j, control = slot,
                     canon = sname .. "." .. slot }
        end
        if slot then
            if by_bus[sname] or send_names[sname] then
                refuse("entry " .. i .. " has to = '" .. raw .. "', but '" .. sname
                    .. "' is a bus, not a stage. Only a stage has slots.")
            else
                undeclared(i, raw)
            end
            return nil
        end
        if by_bus[sname] then
            return { kind = "bus", name = sname, canon = "bus:" .. sname }
        end
        if send_names[sname] then
            return { kind = "send", name = sname, canon = "send:" .. sname }
        end
        undeclared(i, raw)
        return nil
    end

    -- Every entry's targets, and what each writer's list is allowed to hold.
    local targets, send_to = {}, {}
    local groups, group_list = {}, {}       -- set key -> conn; conns in first-writer order
    local named = {}                        -- bus name -> conn
    for _, name in ipairs(bus_list) do
        named[name] = { key = "bus:" .. name, label = "bus '" .. name .. "'",
                        writers = {}, name = name }
    end

    for i, entry in ipairs(stages) do
        local to = entry.to
        if type(to) == "table" and #to == 0 then to = nil end   -- an empty list is no `to`
        if to == nil then
            if entry.bus ~= nil then
                refuse("bus '" .. entry.bus .. "' has no `to`, so nothing reads it.")
                return nil
            end
            goto continue
        end
        local list
        if type(to) == "string" then
            list = { to }
        elseif type(to) == "table" then
            list = to
        else
            refuse("entry " .. i .. " has a malformed `to`. It is a "
                .. "string or a list of strings.")
            return nil
        end
        do
            local seen, res = {}, {}
            for _, raw in ipairs(list) do
                if type(raw) ~= "string" then
                    refuse("entry " .. i .. " has a `to` entry that is not a string ("
                        .. type(raw) .. ").")
                    return nil
                end
                local t = resolve_target(i, raw)
                if not t then return nil end
                if seen[t.canon] then
                    refuse("entry " .. i .. " names '" .. raw .. "' twice in `to`.")
                    return nil
                end
                seen[t.canon] = true
                res[#res + 1] = t
            end
            targets[i] = res

            local desc = (type(to) == "string") and to or table.concat(list, ", ")
            local n_send, n_bus, n_slot = 0, 0, 0
            for _, t in ipairs(res) do
                if t.kind == "send" then n_send = n_send + 1
                elseif t.kind == "bus" then n_bus = n_bus + 1
                else n_slot = n_slot + 1 end
            end

            if entry.bus ~= nil then
                if n_send > 0 or n_bus > 0 then
                    refuse("bus '" .. entry.bus .. "' has to = " .. desc .. ". A bus "
                        .. "reaches stage inputs or controls only; route a mix to a "
                        .. "send or another bus through a stage (send<W>).")
                    return nil
                end
                named[entry.bus].targets = res
            else
                if entry.args and entry.args.out ~= nil then
                    refuse("stage " .. i .. " ('" .. tostring(entry.def) .. "') has both "
                        .. "to = '" .. desc .. "' and args.out -- pick one.")
                    return nil
                end
                if n_send > 0 or n_bus > 0 then
                    if #res > 1 then
                        refuse("stage " .. i .. " has to = { " .. desc .. " }, which "
                            .. "mixes a " .. (n_send > 0 and "~sends bus" or "named bus")
                            .. " with other targets. A stage has one `out`, so a "
                            .. "~sends or named bus must be its only target.")
                        return nil
                    end
                    if n_send > 0 then
                        send_to[i] = res[1].name
                    else
                        table.insert(named[res[1].name].writers, i)
                    end
                else
                    local canons = {}
                    for _, t in ipairs(res) do canons[#canons + 1] = t.canon end
                    table.sort(canons)
                    local setkey = table.concat(canons, "|")
                    local g = groups[setkey]
                    if not g then
                        g = { key = "link" .. i, label = "stage " .. i, writers = {},
                              targets = res }
                        groups[setkey] = g
                        group_list[#group_list + 1] = g
                    end
                    table.insert(g.writers, i)
                end
            end
        end
        ::continue::
    end

    local conns = {}
    for _, g in ipairs(group_list) do conns[#conns + 1] = g end
    for _, name in ipairs(bus_list) do
        local c = named[name]
        if not c.targets then
            refuse("bus '" .. name .. "' has no `to`, so nothing reads it.")
            return nil
        end
        if #c.writers < 1 then
            refuse("bus '" .. name .. "' is written by no stage. Check the spelling "
                .. "of the `to` that should name it.")
            return nil
        end
        conns[#conns + 1] = c
    end

    local out_w = send_map and send_map.out_widths or {}
    local in_w = send_map and send_map.in_widths or nil
    local function in_widths_of(j)
        local rws = in_w and in_w[stages[j].def]
        if type(rws) == "number" then rws = { rws } end
        return rws
    end

    local fed = {}                          -- receiver slot -> conn
    for _, c in ipairs(conns) do
        -- One bus per receiver slot.
        for _, t in ipairs(c.targets) do
            local other = fed[t.canon]
            if other and other ~= c then
                refuse(other.label .. " and " .. c.label .. " both write into '"
                    .. t.canon .. "' but not with identical `to` lists, so one "
                    .. "would silently add onto the other. Give them a shared "
                    .. "`{ bus = \"name\", to = { ... } }` entry and `to` it from "
                    .. "each.")
                return nil
            end
            fed[t.canon] = c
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
        end

        -- A bus carries one width: its writers must agree.
        local bus_w
        for _, w in ipairs(c.writers) do
            local ww = out_w[stages[w].def]
            if ww then
                if bus_w and bus_w ~= ww then
                    refuse(c.label .. " is written by stages of different widths ("
                        .. bus_w .. " and " .. ww .. " channels). Every writer onto "
                        .. "one bus must write the same width.")
                    return nil
                end
                bus_w = ww
            end
        end

        for _, t in ipairs(c.targets) do
            local r = t.stage
            -- Ordering: list order is execution order.
            for _, w in ipairs(c.writers) do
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
                for _, w in ipairs(c.writers) do
                    local ww = out_w[stages[w].def]
                    if ww and ww ~= 1 then
                        refuse("stage " .. w .. " ('" .. tostring(stages[w].def)
                            .. "') writes " .. ww .. " channels, but '" .. t.canon
                            .. "' is a control map, which takes one. Map from a "
                            .. "1-wide stage.")
                        return nil
                    end
                end
            elseif in_w then
                -- A slot the receiver does not have would read nothing, forever.
                local rws = in_widths_of(r)
                if not rws or t.k > #rws then
                    refuse("stage " .. r .. " ('" .. tostring(stages[r].def) .. "') "
                        .. (rws and ("has " .. #rws .. " input(s)") or "has no input")
                        .. ", so '" .. t.canon .. "' does not exist.")
                    return nil
                end
                -- A reader WIDER than its writer reads channels nothing writes;
                -- narrower is fine (send4 takes the first 4 of a 16ch source).
                local rw = rws[t.k]
                for _, w in ipairs(c.writers) do
                    local sw = out_w[stages[w].def]
                    if rw and sw and rw > sw then
                        local inname = (t.k >= 2) and (" (input in" .. t.k .. ")") or ""
                        local msg = "stage " .. r .. " ('" .. tostring(stages[r].def)
                            .. "')" .. inname .. " reads " .. rw .. " channels but stage "
                            .. w .. " ('" .. tostring(stages[w].def) .. "') writes " .. sw .. "."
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

    local plan = { out = {}, send_to = send_to, ins = {}, maps = {}, keys = {} }
    for _, c in ipairs(conns) do
        plan.keys[#plan.keys + 1] = c.key
        for _, w in ipairs(c.writers) do plan.out[w] = c.key end
        for _, t in ipairs(c.targets) do
            if t.kind == "in" then
                plan.ins[t.stage] = plan.ins[t.stage] or {}
                table.insert(plan.ins[t.stage], { t.arg, c.key })
            else
                plan.maps[t.stage] = plan.maps[t.stage] or {}
                table.insert(plan.maps[t.stage], { t.control, c.key })
            end
        end
    end
    -- Sorted so the messages come out in a deterministic order regardless of
    -- Lua's table iteration order.
    for _, l in pairs(plan.ins) do table.sort(l, function(a, b) return a[1] < b[1] end) end
    for _, l in pairs(plan.maps) do table.sort(l, function(a, b) return a[1] < b[1] end) end
    return plan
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
--- EVERY CONNECTION IS A BUS, AND THE WRITER DECLARES IT. A stage's `to` says
--- where its output goes; the stage it names reads that bus through its `in`
--- control. A stage-to-stage `to` uses an unnamed bus that belongs to the writer.
--- A named bus (`{ bus = "harm", to = { ... } }`) is the very same kind of bus
--- with a name, so several writers can share it -- it is not a special
--- mechanism, just a shared one. One writer feeding several readers costs ONE
--- bus, not one per reader, because `In.ar` does not consume a bus:
---
---     stages = {
---         { name = "src", def = "noiseSynth", to = { "d1", "d2" } },   -- fan-out
---         { name = "d1",  def = "distortStage" },                      -- both read
---         { name = "d2",  def = "distortStage" },                      -- ...one bus
---     }
---
--- A `to` list is always fan-out; nothing in it is positional. A stage with no
--- `to` leaves its `out` at -1 (silence), and a stage nothing writes to reads
--- silence: there is no "previous stage" default.
---
--- MULTI-INPUT: the autotune chord chain. `voice` feeds three readers, a
--- tracker feeds a quantizer that fans out to three taps, each tap MAPS onto a
--- saw's `freq`, the three saws share the named bus `harm`, and `harm` is the
--- second input (`in2`) of both the cross-synth and the vocoder, whose first
--- input (`in`) is the voice:
---
---     stages = {
---         { name = "voice", def = "bufPlayer",  to = { "track", "xsynth", "vocoder" } },
---         { name = "track", def = "pitchTrack", to = "quant" },
---         { name = "quant", def = "pitchQuantizeBuf", to = { "tap1", "tap2", "tap3" } },
---         { name = "tap1",  def = "bufTap", to = "saw1.freq", args = { index = 0 } },
---         { name = "tap2",  def = "bufTap", to = "saw2.freq", args = { index = 1 } },
---         { name = "tap3",  def = "bufTap", to = "saw3.freq", args = { index = 2 } },
---         { name = "saw1",  def = "sawtooth", to = "harm" },
---         { name = "saw2",  def = "sawtooth", to = "harm" },
---         { name = "saw3",  def = "sawtooth", to = "harm" },
---         { bus  = "harm",  to = { "xsynth.in2", "vocoder.in2" } },
---         { name = "xsynth",  def = "weightedCrossSynth", to = "xpan" },
---         { name = "vocoder", def = "moogVocoder",        to = "vpan" },
---         { name = "xpan", def = "renderHoa3", to = "ambi", args = { pos = -45 } },
---         { name = "vpan", def = "renderHoa3", to = "ambi", args = { pos = 45 } },
---     }
---
--- The wiring convention is two control names, and it is why nothing here needs
--- to know anything about a particular def: the writer's `out` (built by
--- ~synthOutputWrapper for an `out:` or `link:` offer) and the reader's `in`
--- (`in2`, ... for a def with several inputs; built by ~synthInputWrapper for a
--- numeric `in:`). A stage that names its own controls opts out of `chain` and
--- wires them by hand.
---
--- A source's own renderings still play. `chain` never touches a level -- those
--- are the cue's, per the rule that an instrument's choices stay at the call
--- site -- so chaining `noiseSynth` into a distortion and giving BOTH `encoded`
--- and `chainOut` a level is parallel dry/wet, not a series insert. Zero the
--- source's own slot for a true insert.
---
--- A map target, `to = "saw1.freq"`, connects the writer's bus to a plain
--- control via `/n_mapa` (audio-rate; the bus's channel 0), instead of that
--- control reading a constant or its own buffer -- for a control a def was not
--- written to read through `in`. The writer must be 1 wide. A later `/n_set` of
--- that control UNMAPS it (scsynth resets the mapping when a control is set
--- directly): a feature, since a cue can always take a param back with a plain
--- set, and a trap, since it silently disconnects a phrase that was supposed to
--- keep driving it.
-- @param output (userdata) MapOSC bundle
-- @param cfg (table)
--    - stages (array, required): per entry, either a stage
--         { def=, args=, name=, to= } or a named bus { bus=, to= }.
--         `name` (string, optional, no `.`) is how a `to` refers to the stage.
--         `to` (string | list of strings, optional) is where the stage's output
--         goes; a list is always fan-out. Each entry is one of:
--             "quant"        that stage's `in`
--             "xsynth.in2"   that stage's `in2` (any `in<k>`; the first is `in`)
--             "saw1.freq"    /n_mapa onto that control (writer must be 1 wide)
--             "harm"         a named bus, declared by a `{ bus = "harm" }` entry
--             "ambi"         a ~sends bus: the stage's `out` is written there,
--                            checked against the def's `out:` width
--         A name resolves as a stage, then a named bus, then a ~sends bus; one
--         name that is two of those is refused, and so is a name that is none
--         (the error lists the stages, buses and ~sends names).
--         A stage with no `to` writes nothing (`out` stays -1).
--         One writer, one bus: a ~sends bus or a named bus must be the only
--         entry in a list; the rest of a list share one fresh bus. Two writers
--         into the same slot are refused unless their `to` lists are identical
--         as sets (they then share a bus and sum); use a named bus otherwise:
--             { name = "v1", def = "sine", to = "harm" }
--             { name = "v2", def = "sine", to = "harm" }
--             { bus = "harm", to = { "vocoder.in2" } }   -- a bus has `to` too
--         A bus's `to` reaches stage inputs and controls only (a send goes
--         through a send<W> stage); a bus nothing writes, or with no `to`, is
--         refused. Its position in the list does not matter.
--         Every writer must come BEFORE each stage it reaches (list order is
--         execution order, so feedback cannot be written down). Writing a slot
--         the receiver does not have (send map in_widths: `in3` on a two-input
--         def, `.in` on a source) is refused, and so is a reader wider than its
--         writer (narrower is fine).
--         `inputs`, `from` and `map` no longer exist; each is refused, naming
--         the `to` that replaces it on the writer.
--         `to` together with args.out, or a bad ~sends `to`, refuses the whole
--         chain. Sends and pan bodies are ordinary stages:
--             { name = "src", def = "mono", to = { "snd", "pan" } }
--             { name = "snd", def = "send2", to = "reverbSend", args = { amp = 0.3 } }
--             { name = "pan", def = "renderVbapMain", to = "main", args = { pos = 0.25 } }
--    - key (string, optional): register the group under this persistent key,
--         as spawn_persistent does -- set_persistent / kill then address the
--         whole chain. A key already running is refused.
--    - group / before / after / action: where the chain's GROUP lands, exactly
--         as on spawn. Defaults to the voice group.
-- @return group_id (int), stage_ids (table) -- indexed by position AND by any
---        `name` a stage was given (a `{ bus = }` entry has no id). nil if the
---        chain could not be built (a malformed stage list, an exhausted bus
---        pool, an unresolvable placement, a stage whose buffers could not be
---        served); nothing is left half-spawned in any of those cases.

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
    -- Wiring, ordering and width checks all live there.
    local plan = resolve_stage_links(stages)
    if not plan then return nil end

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

    -- ONE BUS PER WRITER GROUP, not one per adjacent pair: writers whose `to`
    -- lists are identical share one, and so does every writer onto a named bus.
    -- A stage nothing reads (the end of a line, or a parallel leaf) needs none
    -- and gets no `out` from here -- a stage's `out` is its destination bus
    -- when it has a `to`.
    local bus_of = {}
    for _, key in ipairs(plan.keys) do
        local bus = sc:poolChainBusFor(group_id, key)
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
        bus_of[key] = bus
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
        if stage.bus ~= nil then goto continue end   -- a named bus is not a node

        -- A shallow copy: `chain` adds controls and the caller's table is
        -- theirs, not ours -- a cue that reuses one stage table per frame would
        -- otherwise accumulate a stale `in` from the previous chain.
        -- pairs covers the array part too, which is where a spliced
        -- legacy sc_lib.phrase() result lives.
        local args = {}
        for k, v in pairs(stage.args or {}) do args[k] = v end
        if to_out[i] then args.out = to_out[i] end
        if plan.out[i] then args.out = bus_of[plan.out[i]] end
        for _, pair in ipairs(plan.ins[i] or {}) do
            args[pair[1]] = bus_of[pair[2]]
        end

        ids[i] = sc_nodes.spawn(output, {
            def      = stage.def,
            args     = args,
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
        for _, pair in ipairs(plan.maps[i] or {}) do
            output:add(prefix("/n_mapa"), ids[i], pair[1], bus_of[pair[2]])
        end

        if stage.name then ids[stage.name] = ids[i] end
        ::continue::
    end

    return group_id, ids
end

return M
