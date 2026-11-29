-- lib.sc.patch: write a chain as expressions (PROTOTYPE, 2026-11-13).
--
--     local p = sc_lib.patch()
--     local t     = p.phraseDriver{ loop = 1, dur = 4 }
--     local car   = p.phrase(t, sc_lib.phrase(110))
--     local index = p.phrase(t, sc_lib.phrase{ y = { 1, 8 } })
--     local modHz = car * 2
--     local mod   = p.fbSine{ freq = modHz }
--     local out   = p.fbSine{ freq = car + mod * (modHz * index) }
--     sc_lib.chain(output, { key = "fm", stages = p:stages(out, "mainPre") })
--
-- The stage list form (lib.sc.defs, `d.<def>(name, args, { to = ... })`) says on
-- each stage where its output GOES. That reads well for audio flow and badly for
-- control maths, where the question is what a value is MADE OF. Here a stage's
-- output is a Lua value (a signal), and a connection is made by using it:
--
--   p.<def>([name], [signal, ...], [args])
--       name      optional, first. Give one to a stage you will sc_lib.set later;
--                 the others are named <def><n> (fbSine1, mul2, ...).
--       signals   the stage's inlets in order: `in`, then `in2`, `in3`, ...
--       args      the def's controls, as for d.<def>. A control whose value is a
--                 signal is MAPPED from it; the rest are sent as numbers.
--   a * b         two signals: a `mul` stage. A signal and a number: a
--                 `scaleOffset` stage (also for / number, + number, - number, -a).
--   a / b         two signals, or a number over a signal: a `div` stage.
--   a % b, a ^ b  a `mod` / `pow` stage, for signals and numbers on either side.
--   a + b         two signals: no stage. Whatever reads the sum gets a cable from
--                 each, and a destination hears the sum of its cables (chain.lua).
--   p:sum(list)   the same sum over a list of signals (a loop's or lib.mapFn's result).
--   sig:to("mainPre", "rev")   cables to a ~sends bus, or to a stage of the same
--                 chain written in the stage list form ("rev", "rev.in2", "flt.freq").
--   sig:out("done")            a named output (phraseDriver's `doneOut`).
--   sig:ch(0)                  channel 0 only (the "0->" prefix of a `to` entry).
--   p:stages([sig, target...]) the stage list, for sc_lib.chain; the optional
--                 arguments are a last `sig:to(target...)`.
--   p:print()     what the patch compiled to, one line per stage (also tostring(p)).
--
-- Nothing here plans or spawns: the result is the same stage tables lib.sc.defs
-- makes, with `to` filled in, in the order they were created. A signal exists
-- before whatever uses it, so that order is already writer-before-reader, and a
-- feedback loop cannot be written (as in the stage list). The list can be mixed
-- with d.<def> stages in one chain: `stages = { p:stages(out, "lowpass"), d.svf("lowpass", ...) }`.
--
-- Mistakes in a patch are errors raised at the line that made them, not
-- warnings: a refused expression would hand back nil, and the next line would
-- fail with a message about arithmetic on nil.

local defs = require("lib.sc.defs")
local sc_phrase = require("lib.sc.phrase")

local M = {}

local Signal = {}
Signal.__index = Signal

local function is_signal(v)
    return type(v) == "table" and getmetatable(v) == Signal
end

-- A signal is a list of terms, each one output of one stage; more than one term
-- is a sum. A term: { stage = <stage table>, key = named output or nil, ch = channel or nil }.
local function signal(patch, terms, name)
    return setmetatable({ patch = patch, terms = terms, name = name }, Signal)
end

local function term_label(term)
    return term.stage.name .. (term.key and (":" .. term.key) or "")
        .. (term.ch and ("[" .. term.ch .. "]") or "")
end

-- One cable from every term of `sig` to `target` ("name", "name.in2", "name.freq", "mainPre").
local function connect(sig, target, level)
    for _, term in ipairs(sig.terms) do
        local stage = term.stage
        stage.to = stage.to or {}
        local list = stage.to
        if term.key then
            list = stage.to[term.key] or {}
            stage.to[term.key] = list
        end
        local entry = (term.ch and (term.ch .. "->") or "") .. target
        for _, have in ipairs(list) do
            if have == entry then
                error(("patch: '%s' reaches '%s' twice. A destination takes one cable from "
                    .. "an output; for twice the level write `x * 2`."):format(term_label(term), target),
                    level + 1)
            end
        end
        list[#list + 1] = entry
    end
end

local function same_patch(a, b, level)
    if a.patch ~= b.patch then
        error("patch: the two signals belong to different sc_lib.patch() objects", level + 1)
    end
end

-- p.<def>([name], [signal, ...], [args])
local function add_stage(patch, def, level, ...)
    local name, args, inlets = nil, nil, {}
    for i = 1, select("#", ...) do
        local v = select(i, ...)
        if type(v) == "string" and i == 1 then
            name = v
        elseif is_signal(v) then
            same_patch(v, { patch = patch }, level + 1)
            inlets[#inlets + 1] = v
        elseif type(v) == "table" and args == nil then
            args = v
        else
            error(("p.%s: argument %d is %s. The arguments are an optional name, then "
                .. "the inlet signals, then one args table."):format(def, i,
                    v == nil and "nil (a signal that was never made?)" or ("a " .. type(v))), level + 1)
        end
    end
    if not name then
        patch.counts[def] = (patch.counts[def] or 0) + 1
        name = patch.prefix .. def .. patch.counts[def]
    end

    -- A control given a signal is mapped from it; the others are plain args. A
    -- sc_lib.phrase{...} object is the phrase def's whole args (d.phrase's short
    -- form) and has no controls of its own to look through.
    local maps
    if type(args) == "table" and getmetatable(args) == nil then
        local plain
        for k, v in pairs(args) do
            if is_signal(v) then
                if not plain then
                    plain = {}
                    for k2, v2 in pairs(args) do plain[k2] = v2 end
                end
                plain[k] = nil
                maps = maps or {}
                maps[#maps + 1] = { control = k, sig = v }
            end
        end
        args = plain or args
    end

    local stage = defs[def](name, args, {})
    patch.list[#patch.list + 1] = stage
    for k, sig in ipairs(inlets) do
        connect(sig, k == 1 and name or (name .. ".in" .. k), level + 1)
    end
    if maps then
        table.sort(maps, function(a, b) return tostring(a.control) < tostring(b.control) end)
        for _, m in ipairs(maps) do
            same_patch(m.sig, { patch = patch }, level + 1)
            connect(m.sig, name .. "." .. tostring(m.control), level + 1)
        end
    end
    return signal(patch, { { stage = stage } }, name)
end

-- sig * scale + offset as one scaleOffset stage (scaleLag 0: a constant has nothing to smooth).
local function scale_offset(sig, scale, offset, level)
    return add_stage(sig.patch, "scaleOffset", level + 1, sig,
        { scale = scale, offset = offset, scaleLag = 0 })
end

local function operands(a, b, op, level)
    local a_sig, b_sig = is_signal(a), is_signal(b)
    if a_sig and b_sig then
        same_patch(a, b, level + 1)
    elseif not (type(a) == "number" or a_sig) or not (type(b) == "number" or b_sig) then
        error(("patch: `%s` between a signal and a %s. A signal combines with a number "
            .. "or another signal."):format(op, type(a_sig and b or a)), level + 1)
    end
    return a_sig, b_sig
end

Signal.__mul = function(a, b)
    local a_sig, b_sig = operands(a, b, "*", 2)
    if a_sig and b_sig then return add_stage(a.patch, "mul", 2, a, b) end
    if a_sig then return scale_offset(a, b, 0, 2) end
    return scale_offset(b, a, 0, 2)
end

Signal.__add = function(a, b)
    local a_sig, b_sig = operands(a, b, "+", 2)
    if not (a_sig and b_sig) then
        if a_sig then return scale_offset(a, 1, b, 2) end
        return scale_offset(b, 1, a, 2)
    end
    local terms = {}
    for _, t in ipairs(a.terms) do terms[#terms + 1] = t end
    for _, t in ipairs(b.terms) do terms[#terms + 1] = t end
    return signal(a.patch, terms)
end

Signal.__unm = function(a)
    return scale_offset(a, -1, 0, 2)
end

Signal.__sub = function(a, b)
    local a_sig, b_sig = operands(a, b, "-", 2)
    if a_sig and b_sig then return a + scale_offset(b, -1, 0, 2) end
    if a_sig then return scale_offset(a, 1, -b, 2) end
    return scale_offset(b, -1, a, 2)
end

-- A two-inlet stage with `sig` on in2 alone. div, mod and pow each have a
-- control that is added to the first inlet, so with nothing cabled there that
-- control IS the first operand: `2 / a` is div{ num = 2 } with `a` on in2.
local function second_inlet(def, args, sig, level)
    local out = add_stage(sig.patch, def, level + 1, args)
    connect(sig, out.name .. ".in2", level + 1)
    return out
end

Signal.__div = function(a, b)
    local a_sig, b_sig = operands(a, b, "/", 2)
    if not b_sig then
        if b == 0 then error("patch: a signal divided by the number 0", 2) end
        return scale_offset(a, 1 / b, 0, 2)
    end
    if a_sig then return add_stage(a.patch, "div", 2, a, b) end
    return second_inlet("div", { num = a }, b, 2)
end

Signal.__mod = function(a, b)
    local a_sig, b_sig = operands(a, b, "%", 2)
    if a_sig and b_sig then return add_stage(a.patch, "mod", 2, a, b) end
    if b_sig then return second_inlet("mod", { num = a }, b, 2) end
    if b == 0 then error("patch: a signal modulo the number 0", 2) end
    return add_stage(a.patch, "mod", 2, a, { den = b })
end

Signal.__pow = function(a, b)
    local a_sig, b_sig = operands(a, b, "^", 2)
    if a_sig and b_sig then return add_stage(a.patch, "pow", 2, a, b) end
    if b_sig then return second_inlet("pow", { base = a }, b, 2) end
    return add_stage(a.patch, "pow", 2, a, { exp = b })
end

--- Cables from this signal to each target: a `~sends` bus, or a stage of the same
--- chain by name ("rev", "rev.in2", "flt.freq"). Returns the signal.
function Signal:to(...)
    for i = 1, select("#", ...) do
        local target = select(i, ...)
        if type(target) ~= "string" then
            error("sig:to: a target is a string (a bus or stage name); to feed another "
                .. "patch stage, pass the signal to it instead", 2)
        end
        connect(self, target, 2)
    end
    return self
end

--- A named output of the stage: `t:out("done")` is phraseDriver's `doneOut`.
function Signal:out(key)
    if #self.terms ~= 1 or self.terms[1].key or self.terms[1].ch then
        error("sig:out: takes the plain output of one stage (not a sum, a channel or another named output)", 2)
    end
    return signal(self.patch, { { stage = self.terms[1].stage, key = key } })
end

--- Channel k (0-based) of this signal only, as one channel.
function Signal:ch(k)
    local terms = {}
    for i, t in ipairs(self.terms) do terms[i] = { stage = t.stage, key = t.key, ch = k } end
    return signal(self.patch, terms)
end

local Patch = {}

-- A plain (unmapped) arg as p:print() shows it.
local function show_value(v)
    if type(v) == "string" then return ("%q"):format(v) end
    if sc_phrase.is_phrase(v) then return "phrase{...}" end
    if type(v) ~= "table" then return tostring(v) end
    if #v == 0 then return next(v) == nil and "{}" or "{...}" end
    local parts = {}
    for i, x in ipairs(v) do
        if i > 6 then parts[i] = "..." break end
        parts[i] = show_value(x)
    end
    return "{ " .. table.concat(parts, ", ") .. " }"
end

-- The patch as text, one line per stage in spawn order, each written the way it
-- was made: `name = def(inlets){ args }`, with a mapped control showing the
-- signal it is mapped from, then `-> targets` for cables that leave the patch.
-- The stage tables only say where an output GOES, so this turns every `to`
-- entry round into an input of the stage it names.
local function describe(patch)
    local index, width = {}, 0
    for i, s in ipairs(patch.list) do
        index[s.name] = i
        width = math.max(width, #s.name)
    end
    local inlets, maps, leaves = {}, {}, {}
    local function add(t, i, k, text)
        t[i] = t[i] or {}
        t[i][k] = t[i][k] or {}
        table.insert(t[i][k], text)
    end
    local function cable(i, key, entry)
        local ch, target = entry:match("^(%d+)%->(.*)$")
        target = target or entry
        local suffix = (key and (":" .. key) or "") .. (ch and ("[" .. ch .. "]") or "")
        local head, tail = target:match("^([^.]+)%.(.+)$")
        local j = index[head or target]
        if not j then
            add(leaves, i, 1, (suffix ~= "" and (suffix .. ": ") or "") .. target)
            return
        end
        local label = patch.list[i].name .. suffix
        local n = (tail == nil or tail == "in") and 1 or tonumber(tail:match("^in(%d+)$"))
        if n then add(inlets, j, n, label) else add(maps, j, tail, label) end
    end
    for i, s in ipairs(patch.list) do
        for k, v in pairs(s.to or {}) do
            if type(k) == "string" then
                for _, entry in ipairs(v) do cable(i, k, entry) end
            end
        end
        for _, entry in ipairs(s.to or {}) do cable(i, nil, entry) end
    end

    local lines = { ("patch: %d stage%s"):format(#patch.list, #patch.list == 1 and "" or "s") }
    for j, s in ipairs(patch.list) do
        local ins, last = {}, 0
        for n in pairs(inlets[j] or {}) do last = math.max(last, n) end
        for n = 1, last do
            ins[n] = inlets[j][n] and table.concat(inlets[j][n], " + ") or "_"
        end
        local seen, keys = {}, {}
        for k in pairs(s.args or {}) do seen[k] = true; keys[#keys + 1] = k end
        for k in pairs(maps[j] or {}) do
            if not seen[k] then keys[#keys + 1] = k end
        end
        table.sort(keys, function(a, b) return tostring(a) < tostring(b) end)
        local args = {}
        for i, k in ipairs(keys) do
            local from = maps[j] and maps[j][k]
            args[i] = tostring(k) .. " = " .. (from and table.concat(from, " + ") or show_value(s.args[k]))
        end
        local text = s.def
        if last > 0 or #args == 0 then text = text .. "(" .. table.concat(ins, ", ") .. ")" end
        if #args > 0 then text = text .. "{ " .. table.concat(args, ", ") .. " }" end
        if leaves[j] then text = text .. "  -> " .. table.concat(leaves[j][1], ", ") end
        lines[#lines + 1] = ("  %-" .. width .. "s = %s"):format(s.name, text)
    end
    return table.concat(lines, "\n")
end

--- Prints what the patch compiled to, one line per stage in spawn order:
--- `name = def(inlets){ args }  -> targets`. Returns the patch.
function Patch:print()
    print(describe(self))
    return self
end

--- The sum of a list of signals, `list[1] + list[2] + ...`: no stage, so whatever
--- reads it gets a cable from each. For a list from a loop or lib.mapFn, where
--- lib.sum would start from the number 0 and `0 + sig` builds a scaleOffset.
function Patch:sum(list)
    if type(self) ~= "table" or rawget(self, "counts") == nil then
        error("p:sum is a method: write p:sum{ a, b, c } (a colon, not a dot)", 2)
    end
    if type(list) ~= "table" or is_signal(list) then
        error("p:sum: takes a list of signals, e.g. p:sum{ a, b, c }", 2)
    end
    local n = table.maxn(list)
    if n == 0 then error("p:sum: the list is empty", 2) end
    local terms = {}
    for i = 1, n do
        local v = list[i]
        if not is_signal(v) then
            error(("p:sum: entry %d is %s"):format(i,
                v == nil and "nil (a signal that was never made?)" or ("a " .. type(v))), 2)
        end
        if v.patch ~= self then
            error(("p:sum: entry %d belongs to a different sc_lib.patch() object"):format(i), 2)
        end
        for _, t in ipairs(v.terms) do terms[#terms + 1] = t end
    end
    return signal(self, terms)
end

--- The stage list, for `sc_lib.chain{ stages = ... }`, in the order the stages
--- were made. `p:stages(out, "mainPre")` first cables `out` to "mainPre".
function Patch:stages(sig, ...)
    if sig ~= nil then
        if not is_signal(sig) then
            error("p:stages: the first argument is the signal to send on, then its targets", 2)
        end
        if select("#", ...) == 0 then
            error("p:stages(sig, ...): say where the signal goes, e.g. p:stages(out, \"mainPre\")", 2)
        end
        for i = 1, select("#", ...) do
            local target = select(i, ...)
            if type(target) ~= "string" then error("p:stages: a target is a string", 2) end
            connect(sig, target, 2)
        end
    end
    return self.list
end

local patch_meta = {
    __index = function(patch, key)
        if Patch[key] then return Patch[key] end
        return function(...) return add_stage(patch, key, 2, ...) end
    end,
    __tostring = describe,
}

--- A new, empty patch. `prefix` goes in front of the generated stage names
--- (`sc_lib.patch("a")` names its stages a_mul1, ...): give one to each patch
--- when two share a chain, since stage names are unique within a chain.
---@param prefix? string
---@return SynthPatch
function M.new(prefix)
    if prefix ~= nil and (type(prefix) ~= "string" or prefix:find(".", 1, true)) then
        error("sc_lib.patch: the prefix is a string without '.'", 2)
    end
    return setmetatable({ list = {}, counts = {}, prefix = prefix and (prefix .. "_") or "" }, patch_meta)
end

M.is_signal = is_signal

return M
