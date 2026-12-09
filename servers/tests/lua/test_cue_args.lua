--[[
Static check: do the cues send SynthDef arguments that exist?

    luajit servers/tests/lua/test_cue_args.lua

Complements the runtime check in lib/sc.lua rather than duplicating it. That one
only sees arguments actually *sent*, so a cue block behind `if nil and ...`, or
one that simply has not run yet, is invisible to it — which is exactly when you
want to know, because you re-enable the block, listen for a change, and hear
nothing. This reads the source instead.

Compares every literal `spawn` / `spawn_persistent` call, every literal stage
of a `chain` call, and every `d.<def>(name, args, opts)` stage constructor
(lib.sc.defs, `d` being whatever local the file binds to it), with the extra
keys d.phrase lifts off its `sc_lib.phrase{...}` spec (`modDepth`, ...),
against proj/<name>/synth_controls.lua, which the SC boot script generates from
the SynthDefs actually loaded.

LIMITS, worth knowing before trusting a clean run:
  - literal tables only. `args` built up dynamically, or a `def` held in a
    variable, is skipped silently. This bites hardest on `chain`, where a
    stage list is exactly the place you factor a repeated stage into a helper
    — `branch(-60, 100)` has no table to read, so it is not checked.
  - comments are stripped first, so commented-out cue code is not checked.
  - a project with no synth_controls.lua is skipped (boot the server to make it).
  - the manifest is as current as the last SC boot for that project. One
    written before a def changed fails cues that are right: boot to regenerate
    it before believing a FAIL that names a renamed control.

Any mismatch is a FAILURE. There is deliberately no allowlist: an argument the
server will discard is a bug whether or not the block it sits in currently runs,
and a tolerated-mismatch list is read attentively for about a week and then
becomes furniture.
]]

-- Keys that appear in an args table but are not SynthDef arguments.
local NOT_AN_ARG = {}

-- ---------------------------------------------------------------------------
local root = (arg[0] or ""):match("^(.*)servers/tests/lua/") or "./"

local function read(path)
    local f = io.open(path, "r")
    if not f then return nil end
    local s = f:read("*a")
    f:close()
    return s
end

--- Strips block and line comments, so commented-out code produces no findings.
local function strip_comments(src)
    src = src:gsub("%-%-%[(=*)%[.-%]%1%]", " ")
    src = src:gsub("%-%-[^\n]*", "")
    return src
end

--- Returns the balanced {...} starting at `from`, or nil.
local function balanced(src, from)
    local depth, i = 0, from
    while i <= #src do
        local c = src:sub(i, i)
        if c == "{" then depth = depth + 1
        elseif c == "}" then
            depth = depth - 1
            if depth == 0 then return src:sub(from, i) end
        end
        i = i + 1
    end
end

--- Keys declared at the TOP level of a table literal. Depth-aware so that
--- `sc_lib.mix({ main = 1 })` and `sc_lib.phrase{ x = {...} }` do not leak
--- their inner keys in -- which is what made a hand-maintained skip list
--- necessary in the first draft.
local function top_level_keys(tbl)
    local keys, braces, parens, i = {}, 0, 0, 1
    while i <= #tbl do
        local c = tbl:sub(i, i)
        if c == "{" then braces = braces + 1
        elseif c == "}" then braces = braces - 1
        elseif c == "(" then parens = parens + 1
        elseif c == ")" then parens = parens - 1
        elseif c == '"' or c == "'" then
            local q = c
            repeat i = i + 1 until i > #tbl or (tbl:sub(i, i) == q and tbl:sub(i - 1, i - 1) ~= "\\")
        elseif braces == 1 and parens == 0 and c:match("[%a_]") then
            local name, rest = tbl:match("^([%a_][%w_]*)%s*=()", i)
            if name and tbl:sub(rest, rest) ~= "=" then
                keys[#keys + 1] = name
                i = rest - 1
            else
                while i <= #tbl and tbl:sub(i, i):match("[%w_]") do i = i + 1 end
                i = i - 1
            end
        end
        i = i + 1
    end
    return keys
end

--- Returns the balanced (...) starting at `from`, or nil.
local function balanced_paren(src, from)
    local depth, i = 0, from
    while i <= #src do
        local c = src:sub(i, i)
        if c == "(" then depth = depth + 1
        elseif c == ")" then
            depth = depth - 1
            if depth == 0 then return src:sub(from, i) end
        end
        i = i + 1
    end
end

--- Every spawn/spawn_persistent call, as { fn, def, args }.
---
--- Two call shapes, because `sc_lib.describe` makes the second one the natural
--- one to write -- you hoist the table into a variable so `describe` and `spawn`
--- can share it, and a scanner that only understood inline literals would go
--- quietly blind exactly when a cue starts checking itself:
---
---     sc_lib.spawn(output, { def = "x", args = {...} })   -- inline
---     sc_lib.spawn(output, params)                        -- hoisted
---
--- The hoisted form is resolved by finding `params = { ... }` in the same file.
--- Only the argument list is searched for the inline `{`, not the rest of the
--- file, so a call with no table cannot capture an unrelated later one.
---
--- `fn` is the function name, because the phrase-param audit below applies to
--- `spawn` but not to `spawn_persistent` (see its note).
local function spawn_calls(src)
    local calls, pos = {}, 1
    while true do
        local s, e, fn = src:find("(spawn[%w_]*)%s*%(", pos)
        if not s then break end
        pos = e + 1

        -- `e` sits on the "(", so the call's own argument list is bounded here.
        local call = balanced_paren(src, e)
        if call then
            local block, brace_at = nil, call:find("{")
            if brace_at then
                block = balanced(call, brace_at)
            else
                -- Hoisted: take the last argument as an identifier and look for
                -- its table literal. `local p = {` and a bare `p = {` both work;
                -- the last assignment in the file wins, which is the same thing
                -- Lua would do for a table built once at load time.
                local name = call:match("([%a_][%w_]*)%s*%)%s*$")
                if name then
                    local at, found = 1, nil
                    while true do
                        local ds, de = src:find("[%a_][%w_]*%s*=%s*{", at)
                        if not ds then break end
                        if src:sub(ds, de):match("^" .. name .. "%s*=") then found = de end
                        at = de
                    end
                    if found then block = balanced(src, src:find("{", found - 1)) end
                end
            end

            if block then
                local def = block:match('def%s*=%s*"([%w_]+)"')
                local as = block:find("args%s*=%s*{")
                local args = as and balanced(block, block:find("{", as))
                if def and args then
                    calls[#calls + 1] = { fn = fn, def = def, args = args }
                end
            end
            pos = s + #call
        end
    end
    return calls
end

--- Every stage table inside a `sc_lib.chain{ stages = { ... } }` call.
---
--- Scanned because a chain stage IS a spawn -- `chain` hands each one to
--- `M.spawn` and its `args` reach /s_new unchanged -- so an argument name the
--- SynthDef does not have is discarded just as silently there as anywhere else.
--- Without this, adding `chain` to a cue would take that whole path out of the
--- check with nothing to say so.
---
--- Reported as `fn = "spawn"`, not `"chain"`, because the unset-param advisory
--- below applies for the same reason it applies to a spawn: a chain stage is a
--- transient voice, spawned complete, with no later `set` to drive
--- it. Only `spawn_persistent` is exempt.
---
--- Same literal-only limitation as spawn_calls, and it bites harder here: a
--- stage list is exactly the place you factor a repeated stage into a helper
--- (`branch(-60, 100)`), and a stage that arrives from a function call has no
--- table to read. Those are skipped silently.
local function chain_calls(src)
    local calls, pos = {}, 1
    while true do
        local s, e = src:find("chain%s*%(", pos)
        if not s then break end
        pos = e + 1

        local call = balanced_paren(src, e)
        if call then
            local ss = call:find("stages%s*=%s*{")
            local stages = ss and balanced(call, call:find("{", ss))
            if stages then
                -- Walk the top-level braces of the stages list, jumping past
                -- each whole balanced block -- so an `args = {...}` nested
                -- inside a stage is never mistaken for a stage of its own.
                local at = 2
                while true do
                    local bs = stages:find("{", at)
                    if not bs then break end
                    local block = balanced(stages, bs)
                    if not block then break end
                    at = bs + #block

                    local def = block:match('def%s*=%s*"([%w_]+)"')
                    local as = block:find("args%s*=%s*{")
                    local args = as and balanced(block, block:find("{", as))
                    if def and args then
                        calls[#calls + 1] = { fn = "spawn", def = def, args = args }
                    end
                end
            end
            pos = s + #call
        end
    end
    return calls
end

-- sc_lib.phrase's own spec keys; any other string key on the spec is an extra.
-- Mirrors CURVE_KEYS in lib/sc/phrase.lua.
local PHRASE_SPEC_KEYS = { x = true, y = true, time = true, val = true, offset = true,
    scale = true, interp = true, norm = true, bezier = true, window = true }

-- Controls of the phrase def the curve and chain own, so an extra may not name
-- them. Mirrors CURVE_CONTROLS in lib/sc/phrase.lua.
local CURVE_CONTROLS = { ["in"] = true, out = true, offset = true, scale = true,
    xBuf = true, yBuf = true, cBuf = true, bezierBuf = true, interp = true,
    winOffset = true, winScale = true }

--- The extra keys of `val`'s sc_lib.phrase{...} spec in a d.phrase call, which
--- d.phrase lifts into the stage args (lift_phrase_extras in lib/sc/defs.lua).
--- `spec_at` is where the short form's bare spec starts; else `val = ...` is
--- looked for in `args`.
local function phrase_extras(call, spec_at, args)
    local src, at = call, spec_at
    if not at and args then
        src = args
        at = select(2, args:find("%f[%w_]val%s*=%s*sc_lib%.phrase%s*%(?%s*{"))
    elseif at then
        at = select(2, call:find("^sc_lib%.phrase%s*%(?%s*{", at))
    end
    local spec = at and balanced(src, at)
    local extras = {}
    for _, k in ipairs(spec and top_level_keys(spec) or {}) do
        if not PHRASE_SPEC_KEYS[k] then extras[#extras + 1] = k end
    end
    return extras
end

--- Every lib.sc.defs stage constructor, `d.<def>(name, args, opts)`, as
--- { fn, def, args, name, extras }. `d` is any local bound to
--- require("lib.sc.defs"). `args` must be a table literal, except for
--- d.phrase's short form, whose bare sc_lib.phrase{...} is its `val`.
--- `extras` (d.phrase only) are the spec's lifted keys. Reported as
--- `fn = "spawn"` for the reason chain_calls gives.
local function builder_calls(src)
    local calls = {}
    for alias in src:gmatch("local%s+([%a_][%w_]*)%s*=%s*require%s*%(?%s*[\"']lib%.sc%.defs[\"']") do
        local pos = 1
        while true do
            local s, e, def = src:find("%f[%w_]" .. alias .. "%.([%a_][%w_]*)%s*%(", pos)
            if not s then break end
            pos = e + 1
            local call = balanced_paren(src, e)
            local name, at
            if call then name, at = call:match('^%(%s*"([^"]*)"%s*,%s*()') end
            local args, extras
            if at and call:sub(at, at) == "{" then
                args = balanced(call, at)
                if def == "phrase" then extras = phrase_extras(call, nil, args) end
            elseif at and def == "phrase" and call:find("^sc_lib%.phrase", at) then
                args = "{ val = 0 }"
                extras = phrase_extras(call, at)
            end
            if args then
                calls[#calls + 1] = { fn = "spawn", def = def, args = args, name = name,
                                      extras = extras }
            end
        end
    end
    return calls
end

--- Controls a chain cable drives, from every `to` string of the form
--- "<stage>.<control>" (optionally "<k>->" first): mapped[stage][control].
--- File-wide and by stage name, so two chains in one file that reuse a name
--- share an entry; it only quiets the advisory below, never a failure.
local function mapped_controls(src)
    local mapped = {}
    for stage, ctl in src:gmatch('"%d*%-?>?([%a_][%w_]*)%.([%a_][%w_]*)"') do
        mapped[stage] = mapped[stage] or {}
        mapped[stage][ctl] = true
    end
    return mapped
end

--- The phrase def's single curve family in a manifest spec, with its defaults,
--- or nil. Mirrors `phrase_family` in lib/sc/args.lua; duplicated rather than
--- required because this file deliberately runs without the engine globals
--- lib.sc needs. Recognised by BOTH xBuf and yBuf, not offset/scale alone.
local function phrase_family(spec)
    if not (spec.xBuf and spec.yBuf) then return nil end
    return { offset = spec.offset and spec.offset.default or 0,
             scale = spec.scale and spec.scale.default or 0 }
end

--- Buffer args that are not half of a phrase pair. Mirrors `buffer_args` in
--- lib/sc/args.lua, for the same reason.
local function buffer_args(spec)
    local owned = {}
    if phrase_family(spec) then
        owned = { xBuf = true, yBuf = true, cBuf = true, bezierBuf = true }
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

local function ls(dir)
    local out, p = {}, io.popen('ls -1 "' .. dir .. '" 2>/dev/null')
    if not p then return out end
    for line in p:lines() do out[#out + 1] = line end
    p:close()
    return out
end

-- ---------------------------------------------------------------------------
local pass, fails, warns = 0, 0, 0

local function fail(msg)
    fails = fails + 1
    print("  FAIL     " .. msg)
end

--- Advisory, not a failure. A phrase param can legitimately be left unset at
--- spawn and driven afterwards by `set`/`/n_set`, and this scan
--- cannot see that happen -- so it reports rather than fails. The runtime
--- warning in lib/sc.lua is the one that knows for certain.
local function warn(msg)
    warns = warns + 1
    print("  unset    " .. msg)
end

print("=== cue args vs synth_controls.lua ===\n")

local projects, checked_files = ls(root .. "proj"), 0
for _, proj in ipairs(projects) do
    local dir = root .. "proj/" .. proj
    local manifest_src = read(dir .. "/synth_controls.lua")
    if manifest_src then
        local chunk = load(manifest_src, proj .. "/synth_controls.lua")
        local ok, controls = false, nil
        if chunk then ok, controls = pcall(chunk) end
        if not ok or type(controls) ~= "table" then
            fail(proj .. "/synth_controls.lua does not load as a Lua table")
        else
            -- One level of subdirectory (e.g. `instr/`) is included too: every
            -- `*.lua` in `dir` itself, plus every `*.lua` inside any non-`.lua`
            -- entry of `dir` (a plain file like `config.json` just fails the
            -- inner `%.lua$` match, so no separate is-directory check is needed).
            local files = {}
            for _, entry in ipairs(ls(dir)) do
                if entry:match("%.lua$") then
                    files[#files + 1] = entry
                else
                    for _, f in ipairs(ls(dir .. "/" .. entry)) do
                        if f:match("%.lua$") then files[#files + 1] = entry .. "/" .. f end
                    end
                end
            end
            for _, file in ipairs(files) do
                if file:match("%.lua$") and file ~= "synth_controls.lua" then
                    local src = read(dir .. "/" .. file)
                    if src then
                        checked_files = checked_files + 1
                        local clean = strip_comments(src)
                        local all_calls = spawn_calls(clean)
                        for _, c in ipairs(chain_calls(clean)) do
                            all_calls[#all_calls + 1] = c
                        end
                        for _, c in ipairs(builder_calls(clean)) do
                            all_calls[#all_calls + 1] = c
                        end
                        local mapped = mapped_controls(clean)
                        for _, call in ipairs(all_calls) do
                            local spec = controls[call.def]
                            if not spec then
                                fail(file .. ": no SynthDef '" .. call.def .. "' in the manifest")
                            else
                                local sent = {}
                                local keys = top_level_keys(call.args)
                                for _, key in ipairs(keys) do
                                    sent[key] = true
                                    -- A Phrase is sent under any key (`val` by
                                    -- convention; Phrase:expand emits the same
                                    -- unprefixed controls whatever the key), so a
                                    -- key holding `sc_lib.phrase` -- or the
                                    -- conventional `val` -- is checked against the
                                    -- xBuf/yBuf family, not as a literal arg name.
                                    local is_phrase = key == "val"
                                        or call.args:find(key .. "%s*=%s*sc_lib%.phrase") ~= nil
                                    local ok_key
                                    if is_phrase and not spec[key] then
                                        ok_key = spec.xBuf and spec.yBuf
                                    else
                                        ok_key = spec[key] ~= nil
                                    end
                                    if not ok_key and not NOT_AN_ARG[key] then
                                        fail(file .. ":" .. call.def .. ":" .. key
                                            .. " -- the SynthDef has no such argument")
                                    else
                                        pass = pass + 1
                                    end
                                end
                                -- d.phrase's lifted extras: a control of the
                                -- phrase def that the curve does not own.
                                for _, key in ipairs(call.extras or {}) do
                                    sent[key] = true
                                    if spec[key] == nil or CURVE_CONTROLS[key] then
                                        fail(file .. ":phrase:" .. key .. " (on the spec) -- not a "
                                            .. "pass-through control of the phrase def")
                                    else
                                        pass = pass + 1
                                    end
                                end

                                -- The other half: a phrase def whose curve the cue
                                -- never sends, whose scale wants a buffer and whose
                                -- offset defaults to 0, is exactly 0 for the
                                -- whole phrase -- silence or a frozen sample.
                                if call.fn == "spawn" then
                                    for ctl in pairs(call.name and mapped[call.name] or {}) do
                                        sent[ctl] = true
                                    end
                                    local fam = phrase_family(spec)
                                    if fam and fam.scale ~= 0 and fam.offset == 0
                                        and not sent.val and not sent.offset
                                        and not sent.yBuf and not sent.bezierBuf then
                                        warn(file .. ":" .. call.def
                                            .. " -- no val or offset sent; reads the null "
                                            .. "buffer, so it is 0")
                                    end
                                    -- Same cause outside the phrase families:
                                    -- outAmpBuf unsent routes the voice to no
                                    -- bus at all. A non-zero default is a
                                    -- sentinel and is fine.
                                    for _, name in ipairs(buffer_args(spec)) do
                                        if spec[name].default == 0 and not sent[name] then
                                            warn(file .. ":" .. call.def .. ":" .. name
                                                .. " -- not sent; reads buffer 0, the null buffer"
                                                .. (name == "outAmpBuf"
                                                    and " -- voice is routed nowhere" or ""))
                                        end
                                    end
                                end
                            end
                        end
                    end
                end
            end
        end
    end
end

print("")
if checked_files == 0 then
    print("no cue files checked -- boot the SC server to generate proj/<name>/synth_controls.lua")
end
print(string.format("---- %d args ok, %d failed, %d unset (%d files) ----",
    pass, fails, warns, checked_files))
if fails > 0 then
    print("     an argument the SynthDef does not have is discarded by the server,")
    print("     silently -- see docs/sc-sequencing-plan.md item 7")
end
if warns > 0 then
    print("     `unset` is advisory: fine if a later /n_set drives the param, a")
    print("     silent voice if not. sc_lib.describe(params) -- same table you pass")
    print("     spawn -- shows all of them.")
end
os.exit(fails > 0 and 1 or 0)
