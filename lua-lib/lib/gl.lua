--[[ lib.gl: write the GL picture of a cue as expressions.

    local gl = require("lib.gl")
    local p = gl.patch()
    local input = p.target("_input")
    p.frame{ to = { input, "screen" } }
    p.flow{ method = 2 }
    local key    = p.lumakey(input, { luma = 1, tol = 0.069, fade = 0.113 })
    local moving = p.motion{ tol = 0.763, fade = 0 }
    local mask   = p.mask_combine(key, moving)
    local loop   = p.feedback(input, { fb = 1, displace_amt = 1, pregain_mask = mask })
    p.layer(1, loop)
    output:set(p:settings())

The engine runs a chain of operations listed in order in the string setting
/gl/chain ("_input lumakey mask_combine feedback"). Images the chain makes are
read by later entries; a target (a name starting with `_`) is an image that
drawables are drawn into. Drawables (frame, contour, hull, layer 1-4, ...) are
switched on with /gl/<x>/enable and drawn into /gl/<x>/to. A patch writes all of
that from the order of the calls, and returns it as the table output:set takes.

Calls on p (a dot, not a colon, except for the last two):

  p.target(name)      a target: "_" then [a-z0-9_]+, at most 8 per patch. It is
                      listed in /gl/chain where it is made. Returns its image.
  p.<operation>(image, ..., [settings])
                      lists the operation in /gl/chain and returns its image.
                      The images fill its inputs in order: lumakey and feedback
                      take `in`; mask_combine and mix take `a`, `b`; a user
                      operation takes its image inputs in file order. The first
                      is required, the others optional.
  p.motion([settings])
                      returns the motion mask. It is not listed in /gl/chain and
                      takes no image.
  p.<drawable>([image], [settings])
                      switches the drawable on (an `enable` in the settings
                      wins). Returns nothing. A drawable with a `tex` setting
                      (contour, hull_filled) takes an optional image first,
                      sent as its tex.
  p.layer(n, image, [settings])
                      layer n; the image is required.
  p.flow{...}, p.defect{...}
                      settings only. Return nothing.
  p:settings()        a new table for output:set: /gl/reset, /gl/chain and
                      every setting written.
  p:print()           the same as text, one setting per line, /gl/chain first
                      (also tostring(p)). Returns p.

An image is what a call returned, or the name of a source as a string:
"camera", "camera_<n>" or "cv_<name>". An operation's or drawable's own image
inputs (in, a, b, tex, a user operation's inputs) are passed as arguments, not
as settings. These settings take an image too, sent as its name: feedback's
pregain_mask and fb_mask, mix's amount_mask, a layer's mask. `to` on a drawable
takes a target, "screen" or a list of them.

Names: a setting's address without /gl/ is split into an owner and a setting,
and every `/` becomes `_`. The owner is the longest operation name or drawable
prefix the address starts with, else its first segment. So /gl/feedback/pregain/mask
is p.feedback{ pregain_mask = ... }, /gl/hull/filled/color is
p.hull_filled{ color = ... }, /gl/defect/min_depth is p.defect{ min_depth = ... }
and /gl/layer/2/mask/invert is p.layer(2, image, { mask_invert = ... }). The
address lists come from the global gl_settings the engine defines; without it
(lua_cli, plain luajit) nothing is checked, every call is accepted and returns
an image, and p:settings() is empty.

Everything a patch does not mention goes back to its value at app start: the
patch sends /gl/reset, which resets every /gl/ setting its bundle does not name.
Of the drawables only the camera image (frame) starts on: p.frame{ enable = false }
leaves it out.
Each operation, drawable, layer and target can be made once per patch.

A mistake is an error raised at the line of the cue that made it. ]]

local M = {}

local this_source = debug.getinfo(1, "S").source

-- Raise `msg` at the first caller outside this file.
local function fail(msg)
    local level = 2
    while true do
        local info = debug.getinfo(level, "Sl")
        if not info then break end
        if info.what ~= "C" and info.source ~= this_source then
            error(("%s:%d: %s"):format(info.short_src, info.currentline, msg), 0)
        end
        level = level + 1
    end
    error(msg, 0)
end

local Image = { __tostring = function(self) return self.name end }
local Patch = {}
local states = setmetatable({}, { __mode = "k" })

local MAX_TARGETS = 8

-- The operations the engine has built in, with their image inputs.
local BUILTIN_OPERATIONS = {
    lumakey = { "in" },
    mask_combine = { "a", "b" },
    feedback = { "in" },
    mix = { "a", "b" },
    motion = {},
}

local MASK_KINDS = { lumakey = true, motion = true, mask_combine = true }

local function is_image(v)
    return type(v) == "table" and getmetatable(v) == Image
end

local function is_source(s)
    if type(s) ~= "string" then return false end
    return s == "camera" or s:match("^camera_%d+$") ~= nil or s:match("^cv_[a-z0-9_]+$") ~= nil
end

local function source_image(name)
    return { name = name, kind = "source", source = true, cv = name:sub(1, 3) == "cv_" }
end

local function describe(img)
    if img.source then return ('the source "%s"'):format(img.name) end
    if img.kind == "target" then return ("the target '%s'"):format(img.name) end
    return ("an image from %s"):format(img.kind)
end

local RULE_TEXT = {
    target = "a target (from p.target)",
    mask = 'a lumakey, motion or mask_combine image or a "cv_<name>" source',
}

local function accepts(rule, img)
    if rule == "target" then return img.kind == "target" end
    if rule == "mask" then return MASK_KINDS[img.kind] == true or (img.source and img.cv) or false end
    return true
end

local function sorted_keys(t)
    local keys = {}
    for k in pairs(t) do keys[#keys + 1] = k end
    table.sort(keys)
    return keys
end

-- The names: owners worked out from a gl_settings table ------------------

local function build_names(gs)
    local ops = {}
    for name, inputs in pairs(BUILTIN_OPERATIONS) do ops[name] = inputs end
    for name, inputs in pairs(gs.operations or {}) do ops[name] = inputs end

    local rests = {}
    for _, addr in ipairs(gs.addresses or {}) do
        local rest = type(addr) == "string" and addr:match("^/gl/(.+)$")
        if rest then rests[#rests + 1] = { addr = addr, rest = rest } end
    end

    -- candidates for an owner: operation names and drawable prefixes
    local candidates, drawable = {}, {}
    for name in pairs(ops) do candidates[name] = true end
    for _, a in ipairs(rests) do
        local prefix = a.rest:match("^(.+)/enable$")
        if prefix and not ops[a.rest:match("^[^/]+")] then
            drawable[prefix] = true
            candidates[prefix] = true
        end
    end

    local owners = {}
    local function owner_of(prefix, addr)
        local name = (prefix:gsub("/", "_"))
        local owner = owners[name]
        if owner and owner.prefix ~= prefix then
            fail(("gl_settings: the addresses %s and %s both give the owner '%s'"):format(
                owner.addr or ("/gl/" .. owner.prefix), addr, name))
        end
        if not owner then
            owner = {
                name = name, prefix = prefix, addr = addr, settings = {},
                inputs = {}, input_set = {},
                kind = ops[prefix] and "operation" or (drawable[prefix] and "drawable" or "settings"),
            }
            owners[name] = owner
        end
        return owner
    end

    for name, inputs in pairs(ops) do
        local owner = owner_of(name, nil)
        for i, input in ipairs(inputs) do
            owner.inputs[i] = input
            owner.input_set[input] = true
        end
    end

    for _, a in ipairs(rests) do
        local best
        for cand in pairs(candidates) do
            if (a.rest == cand or a.rest:sub(1, #cand + 1) == cand .. "/")
                and (not best or #cand > #best) then
                best = cand
            end
        end
        best = best or a.rest:match("^[^/]+")
        local tail = a.rest:sub(#best + 2)
        if tail ~= "" then
            local owner = owner_of(best, a.addr)
            owner.addr = owner.addr or a.addr
            local setting = (tail:gsub("/", "_"))
            local have = owner.settings[setting]
            if have then
                fail(("gl_settings: the addresses %s and %s both give p.%s the setting '%s'"):format(
                    have, a.addr, owner.name, setting))
            end
            owner.settings[setting] = a.addr
        end
    end

    for _, owner in pairs(owners) do
        if owner.kind == "drawable" and owner.settings.tex then
            owner.inputs[1] = "tex"
            owner.input_set.tex = true
        end
    end

    local layers = {}
    for name, owner in pairs(owners) do
        local n = name:match("^layer_(%d+)$")
        if n and owner.kind == "drawable" then layers[tonumber(n)] = owner end
    end
    local names = { owners = owners, layers = layers }
    for _, owner in pairs(owners) do owner.names = names end
    return names
end

local cached_source, cached_names

local function names_for(gs)
    if cached_source ~= gs then
        cached_names = build_names(gs)
        cached_source = gs
    end
    return cached_names
end

local function known_list(names)
    local list = { "target" }
    for name in pairs(names.owners) do
        if not names.owners[name].name:match("^layer_%d+$") or names.owners[name].kind ~= "drawable" then
            list[#list + 1] = name
        end
    end
    if next(names.layers) then list[#list + 1] = "layer" end
    table.sort(list)
    return table.concat(list, ", ")
end

-- Checking one call -------------------------------------------------------

local function call_form(owner)
    local n = owner.name:match("^layer_(%d+)$")
    if n and owner.kind == "drawable" then return ("p.layer(%s, image, ...)"):format(n) end
    return ("p.%s(image, ...)"):format(owner.name)
end

local function label_of(owner)
    local n = owner.name:match("^layer_(%d+)$")
    if n and owner.kind == "drawable" then return ("p.layer(%s)"):format(n) end
    return "p." .. owner.name
end

-- p:frame{...} and p:target(...) pass p itself first.
local function check_dot(p, label, ...)
    if select("#", ...) >= 1 and (...) == p then
        fail(("%s was called with a colon; it takes a dot: %s(...)"):format(label, label))
    end
end

-- Sort the arguments into images and one settings table (last, no metatable).
local function collect(p, label, ...)
    local n = select("#", ...)
    local images, settings = {}, nil
    for i = 1, n do
        local v = select(i, ...)
        local t = type(v)
        if v == nil then
            fail(("%s: argument %d is nil (an image that was never made?)"):format(label, i))
        elseif is_image(v) then
            if v.patch ~= p then
                fail(("%s: argument %d is an image from another patch"):format(label, i))
            end
            images[#images + 1] = v
        elseif t == "string" then
            if not is_source(v) then
                fail(('%s: argument %d is the string "%s", which is not an image. An image is what a p. call '
                    .. 'returned, or a source name: "camera", "camera_<n>", "cv_<name>"'):format(label, i, v))
            end
            images[#images + 1] = source_image(v)
        elseif t == "table" and getmetatable(v) == nil then
            if i ~= n then
                fail(("%s: argument %d is the settings table, which comes last"):format(label, i))
            end
            settings = v
        else
            fail(("%s: argument %d is %s; the arguments are images, then one settings table"):format(
                label, i, t == "table" and "a table that is neither an image nor a plain settings table"
                    or ("a " .. t)))
        end
    end
    return images, settings
end

local function claim(st, key, what)
    if st.made[key] then fail(("%s was made twice in one patch"):format(what)) end
end

local function setting_rule(owner, key)
    if owner.name == "feedback" and (key == "pregain_mask" or key == "fb_mask") then return "mask" end
    if owner.name == "mix" and key == "amount_mask" then return "any" end
    if owner.kind == "drawable" and owner.name:match("^layer_%d+$") and key == "mask" then return "any" end
    return nil
end

local function input_rule(owner, input)
    if owner.name == "feedback" and input == "in" then return "target" end
    if owner.name == "mask_combine" and (input == "a" or input == "b") then return "mask" end
    return nil
end

local function check_input(label, input, rule, img)
    if rule and not accepts(rule, img) then
        fail(("%s: input '%s' takes only %s, not %s"):format(label, input, RULE_TEXT[rule], describe(img)))
    end
end

local function unknown_setting(owner, label, key)
    local best
    for name, other in pairs(owner.names.owners) do
        if name:sub(1, #owner.name + 1) == owner.name .. "_" then
            local rest = name:sub(#owner.name + 2)
            if key:sub(1, #rest + 1) == rest .. "_" and other.settings[key:sub(#rest + 2)] then
                if not best or #name > #best.name or (#name == #best.name and name < best.name) then
                    best = { name = name, setting = key:sub(#rest + 2) }
                end
            end
        end
    end
    if best then
        fail(("%s has no setting '%s'; it is p.%s{ %s = ... }"):format(label, key, best.name, best.setting))
    end
    local list = {}
    for _, name in ipairs(sorted_keys(owner.settings)) do
        if not owner.input_set[name] then list[#list + 1] = name end
    end
    fail(("%s has no setting '%s'. Its settings: %s"):format(label, key,
        #list > 0 and table.concat(list, ", ") or "(none)"))
end

local function to_value(p, label, v)
    local targets, words = {}, {}
    local function one(item)
        if item == "screen" then
            words[#words + 1] = "screen"
        elseif is_image(item) and item.kind == "target" then
            if item.patch ~= p then fail(label .. ": `to` has a target from another patch") end
            words[#words + 1] = item.name
            targets[#targets + 1] = item
        else
            fail(label .. ': `to` takes a target (from p.target), "screen", or a non-empty list of them')
        end
    end
    if type(v) == "table" and getmetatable(v) == nil then
        if #v == 0 then fail(label .. ': `to` takes a target (from p.target), "screen", or a non-empty list of them') end
        for i = 1, #v do one(v[i]) end
    else
        one(v)
    end
    return table.concat(words, " "), targets
end

local function plain_value(label, key, v)
    local t = type(v)
    if t == "number" or t == "boolean" or t == "string" then return end
    if t == "table" and getmetatable(v) == nil then
        local count = 0
        for k, item in pairs(v) do
            count = count + 1
            if type(item) ~= "number" or type(k) ~= "number" then count = -1 break end
        end
        if count == #v then return end
    end
    fail(("%s: setting '%s' takes a number, boolean, string or list of numbers"):format(label, key))
end

-- Check a settings table; fill ctx.writes (address -> value), ctx.shown, ctx.targets.
local function check_settings(p, owner, label, settings, ctx)
    if not settings then return end
    for k in pairs(settings) do
        if type(k) ~= "string" then
            fail(("%s: settings are named; found the key %s"):format(label, tostring(k)))
        end
    end
    for _, key in ipairs(sorted_keys(settings)) do
        local value = settings[key]
        if owner.input_set[key] then
            fail(("%s: '%s' is an input, not a setting; pass it as an argument: %s"):format(
                label, key, call_form(owner)))
        end
        local addr = owner.settings[key]
        if not addr then unknown_setting(owner, label, key) end
        local rule = setting_rule(owner, key)
        if owner.kind == "drawable" and key == "to" then
            local text, targets = to_value(p, label, value)
            ctx.writes[addr] = text
            for _, t in ipairs(targets) do ctx.targets[#ctx.targets + 1] = t end
        elseif rule then
            local img
            if is_image(value) then
                if value.patch ~= p then
                    fail(("%s: setting '%s' is an image from another patch"):format(label, key))
                end
                img = value
            elseif is_source(value) then
                img = source_image(value)
            else
                fail(('%s: setting \'%s\' takes an image (what a p. call returned, or a source name)'):format(
                    label, key))
            end
            if not accepts(rule, img) then
                fail(("%s: setting '%s' takes only %s, not %s"):format(label, key, RULE_TEXT[rule], describe(img)))
            end
            ctx.writes[addr] = img.name
            if img.order then ctx.shown[#ctx.shown + 1] = img end
        elseif is_image(value) then
            fail(("%s: setting '%s' does not take an image"):format(label, key))
        else
            plain_value(label, key, value)
            ctx.writes[addr] = value
        end
    end
end

local function commit(st, ctx)
    for addr, v in pairs(ctx.writes) do st.written[addr] = v end
end

local function new_image(p, name, kind, order)
    return setmetatable({ patch = p, name = name, kind = kind, order = order }, Image)
end

-- The calls ---------------------------------------------------------------

local function call_operation(p, st, owner, ...)
    local label = "p." .. owner.name
    check_dot(p, label, ...)
    local images, settings = collect(p, label, ...)
    local inputs = owner.inputs
    if #images > #inputs then
        fail(("%s takes %s, got %d"):format(label,
            #inputs == 0 and "no image" or (#inputs .. " image(s): " .. table.concat(inputs, ", ")), #images))
    end
    if #inputs >= 1 and #images == 0 then
        fail(("%s needs an image for its input '%s': %s"):format(label, inputs[1], call_form(owner)))
    end
    claim(st, owner.name, label)
    local ctx = { writes = {}, shown = {}, targets = {} }
    for i, img in ipairs(images) do
        check_input(label, inputs[i], input_rule(owner, inputs[i]), img)
        ctx.writes["/gl/" .. owner.prefix .. "/" .. inputs[i]] = img.name
    end
    check_settings(p, owner, label, settings, ctx)
    st.made[owner.name] = true
    commit(st, ctx)
    if owner.name == "motion" then
        return new_image(p, owner.name, owner.name, nil)
    end
    st.chain[#st.chain + 1] = owner.name
    return new_image(p, owner.name, owner.name, #st.chain)
end

local function call_drawable(p, st, owner, label, require_image, ...)
    local images, settings = collect(p, label, ...)
    local takes_image = owner.input_set.tex
    if #images > 1 or (#images == 1 and not takes_image) then
        fail(("%s takes %s"):format(label, takes_image and "one image" or "no image"))
    end
    if require_image and #images == 0 then
        fail(("%s needs an image: %s"):format(label, call_form(owner)))
    end
    claim(st, owner.name, label)
    local ctx = { writes = {}, shown = {}, targets = {} }
    if images[1] then
        ctx.writes[owner.settings.tex] = images[1].name
        if images[1].order then ctx.shown[1] = images[1] end
    end
    check_settings(p, owner, label, settings, ctx)
    local enable = owner.settings.enable
    if enable and ctx.writes[enable] == nil then ctx.writes[enable] = true end
    for _, t in ipairs(ctx.targets) do
        for _, img in ipairs(ctx.shown) do
            if img.order >= t.order then
                fail(("%s is drawn into the target '%s' while showing '%s', which is that target or was made "
                    .. "after it; the chain reads earlier entries only"):format(label, t.name, img.name))
            end
        end
    end
    st.made[owner.name] = true
    commit(st, ctx)
end

local function call_settings_only(p, st, owner, ...)
    local label = "p." .. owner.name
    check_dot(p, label, ...)
    local images, settings = collect(p, label, ...)
    if #images > 0 then fail(label .. " takes no image") end
    claim(st, owner.name, label)
    local ctx = { writes = {}, shown = {}, targets = {} }
    check_settings(p, owner, label, settings, ctx)
    st.made[owner.name] = true
    commit(st, ctx)
end

local function call_target(p, st, ...)
    check_dot(p, "p.target", ...)
    local name = ...
    if select("#", ...) ~= 1 or type(name) ~= "string" then
        fail('p.target takes one name: p.target("_input")')
    end
    if not name:match("^_[a-z0-9_]+$") then
        fail(("p.target: '%s' is not a target's name (\"_\" then [a-z0-9_]+)"):format(name))
    end
    claim(st, name, "the target '" .. name .. "'")
    if st.targets >= MAX_TARGETS then
        fail(("p.target: '%s' is past the limit of %d targets"):format(name, MAX_TARGETS))
    end
    st.made[name] = true
    st.targets = st.targets + 1
    st.chain[#st.chain + 1] = name
    return new_image(p, name, "target", #st.chain)
end

local function call_layer(p, st, names, ...)
    check_dot(p, "p.layer", ...)
    local n = ...
    if type(n) ~= "number" then
        fail("p.layer takes the layer's number first: p.layer(1, image, ...)")
    end
    local owner = names.layers[n]
    if not owner then
        local list = {}
        for _, k in ipairs(sorted_keys(names.layers)) do list[#list + 1] = tostring(k) end
        fail(("p.layer(%s): there is no such layer. Layers: %s"):format(tostring(n), table.concat(list, ", ")))
    end
    return call_drawable(p, st, owner, label_of(owner), true, select(2, ...))
end

-- p:settings() text -------------------------------------------------------

local function format_value(v)
    local t = type(v)
    if t == "string" then return ("%q"):format(v) end
    if t == "number" then return ("%.14g"):format(v) end
    if t == "table" then
        if #v == 0 then return "{}" end
        local parts = {}
        for i, item in ipairs(v) do parts[i] = ("%.14g"):format(item) end
        return "{ " .. table.concat(parts, ", ") .. " }"
    end
    return tostring(v)
end

local function settings_of(p)
    local st = states[p]
    local out = {}
    if not st.names then return out end
    out["/gl/reset"] = 1
    out["/gl/chain"] = table.concat(st.chain, " ")
    for addr, v in pairs(st.written) do out[addr] = v end
    return out
end

local function text_of(p)
    local out = settings_of(p)
    local keys = {}
    for k in pairs(out) do
        if k ~= "/gl/chain" then keys[#keys + 1] = k end
    end
    table.sort(keys)
    if out["/gl/chain"] then table.insert(keys, 1, "/gl/chain") end
    local lines = {}
    for i, k in ipairs(keys) do
        lines[i] = ('["%s"] = %s,'):format(k, format_value(out[k]))
    end
    return table.concat(lines, "\n")
end

local function method_check(self, name, form)
    if type(self) ~= "table" or not states[self] then
        fail(("p.%s() was called with a dot; it takes a colon: %s"):format(name, form))
    end
end

local methods = {
    settings = function(self)
        method_check(self, "settings", "p:settings()")
        return settings_of(self)
    end,
    print = function(self)
        method_check(self, "print", "p:print()")
        local text = text_of(self)
        if text ~= "" then print(text) end
        return self
    end,
}

Patch.__tostring = function(self) return text_of(self) end

Patch.__index = function(p, key)
    if type(key) ~= "string" then return nil end
    if methods[key] then return methods[key] end
    local st = states[p]
    local names = st.names
    if not names then
        if key == "target" then
            return function(name) return new_image(p, type(name) == "string" and name or "target", "target", nil) end
        end
        return function() return new_image(p, key, key, nil) end
    end
    if key == "target" then
        return function(...) return call_target(p, st, ...) end
    end
    if key == "layer" and next(names.layers) then
        return function(...) return call_layer(p, st, names, ...) end
    end
    local owner = names.owners[key]
    if not owner then
        fail(("p.%s is not an operation or drawable. Known: %s"):format(key, known_list(names)))
    end
    if owner.kind == "drawable" then
        local n = key:match("^layer_(%d+)$")
        if n then
            fail(("p.%s is not a call; a layer is p.layer(%s, image, ...)"):format(key, n))
        end
        return function(...)
            check_dot(p, "p." .. key, ...)
            return call_drawable(p, st, owner, "p." .. key, false, ...)
        end
    elseif owner.kind == "operation" then
        return function(...) return call_operation(p, st, owner, ...) end
    end
    return function(...) return call_settings_only(p, st, owner, ...) end
end

--- A new, empty patch. Reads the global `gl_settings` (the engine's address list
--- and user operations) once per table; without it nothing is checked.
---@return table p
function M.patch()
    local gs = rawget(_G, "gl_settings")
    local p = setmetatable({}, Patch)
    states[p] = {
        names = type(gs) == "table" and names_for(gs) or nil,
        chain = {}, made = {}, written = {}, targets = 0,
    }
    return p
end

return M
