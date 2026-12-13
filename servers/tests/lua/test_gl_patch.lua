---@diagnostic disable: undefined-global, undefined-field
-- Standalone tests for lib.gl (gl.patch): expressions compile to the /gl/ settings
-- table output:set takes.
--
--   luajit servers/tests/lua/test_gl_patch.lua
--
-- Run from the repo root.
-- Exits non-zero if any check fails.

package.path = "./lua-lib/?.lua;./lua-lib/lib/?.lua;" .. package.path

local fails = 0
local function check(name, got, want)
    local ok = (tostring(got) == tostring(want))
    if not ok then fails = fails + 1 end
    print(string.format("%-62s %s  got=%s want=%s",
        name, ok and "ok " or "FAIL", tostring(got), tostring(want)))
end

local SELF = debug.getinfo(1, "S").short_src

-- `f` must be a one-line function whose body is the call that should fail: the
-- message must start with this file's name and f's line, and contain `snippet`.
local function errcheck(name, f, snippet)
    local ok, msg = pcall(f)
    msg = tostring(msg)
    local prefix = ("%s:%d: "):format(SELF, debug.getinfo(f, "S").linedefined)
    local good = (not ok) and msg:sub(1, #prefix) == prefix and msg:find(snippet, 1, true) ~= nil
    if not good then fails = fails + 1 end
    print(string.format("%-62s %s%s", name, good and "ok " or "FAIL",
        good and "" or ("  got=" .. msg .. "  want prefix=" .. prefix .. " and '" .. snippet .. "'")))
end

local function flat(t)
    local keys = {}
    for k in pairs(t) do keys[#keys + 1] = k end
    table.sort(keys)
    local out = {}
    for i, k in ipairs(keys) do
        local v = t[k]
        if type(v) == "table" then v = "{" .. table.concat(v, ",") .. "}" end
        out[i] = k .. "=" .. tostring(v)
    end
    return table.concat(out, "\n")
end

local function same(name, got, want) check(name, flat(got), flat(want)) end

-- gl_settings ---------------------------------------------------------------

-- The engine's /gl/ settings, without the "/gl/"; layers 2-4 are like layer 1.
local ADDRESSES = [[
    contour/color contour/enable contour/invert contour/order contour/tex contour/to
    defect/dot/color defect/dot/enable defect/dot/order defect/dot/radius defect/dot/to
    defect/line/color defect/line/enable defect/line/order defect/line/to defect/line/width
    defect/min_depth feedback/decay feedback/displace/amt feedback/fb feedback/fb/invert
    feedback/fb/mask feedback/in feedback/pregain feedback/pregain/invert feedback/pregain/mask
    flow/height flow/lambda flow/method flow/radius frame/brightness frame/contrast
    frame/drawRange/feather frame/drawRange/x frame/drawRange/y frame/enable frame/gamma
    frame/order frame/saturation frame/to frame/vignette/fadeSize frame/vignette/xyr hull/color
    hull/enable hull/filled/color hull/filled/enable hull/filled/invert hull/filled/order
    hull/filled/tex hull/filled/to hull/order hull/to hull/width invert/amount invert/inputImage
    layer/1/color layer/1/enable layer/1/invert layer/1/mask layer/1/mask/invert layer/1/order
    layer/1/tex layer/1/to lua_bezier/color lua_bezier/enable lua_bezier/order lua_bezier/points
    lua_bezier/resolution lua_bezier/to lua_bezier/width lua_shape/color lua_shape/enable
    lua_shape/order lua_shape/points lua_shape/to lua_shape/width lumakey/fade lumakey/in
    lumakey/luma lumakey/mix lumakey/tol mask_combine/a mask_combine/a/invert mask_combine/b
    mask_combine/b/invert mask_combine/op minrect/color minrect/enable minrect/order minrect/to
    minrect/width mix/a mix/amount mix/amount/invert mix/amount/mask mix/b motion/fade
    motion/mix motion/tol rgb_split/amount rgb_split/angle rgb_split/inputImage trails/decay
    trails/inputImage
]]
local addresses = {}
for a in ADDRESSES:gmatch("%S+") do
    addresses[#addresses + 1] = "/gl/" .. a
    if a:match("^layer/1/") then
        for n = 2, 4 do addresses[#addresses + 1] = "/gl/" .. a:gsub("^layer/1", "layer/" .. n) end
    end
end

local function real_settings()
    return {
        addresses = addresses,
        operations = { rgb_split = { "inputImage" }, invert = { "inputImage" }, trails = { "inputImage" } },
    }
end
gl_settings = real_settings()

local gl = require("lib.gl")

-- 1. the sketch -------------------------------------------------------------

local function sketch()
    local p = gl.patch()
    local input = p.target("_input")
    p.frame{ to = { input, "screen" } }
    p.flow{ method = 2 }
    local key    = p.lumakey(input, { luma = 1, tol = 0.069, fade = 0.113 })
    local moving = p.motion{ tol = 0.763, fade = 0 }
    local mask   = p.mask_combine(key, moving)
    local loop   = p.feedback(input, { fb = 1, displace_amt = 1, pregain_mask = mask })
    p.layer(1, loop)
    return p
end

same("sketch", sketch():settings(), {
    ["/gl/reset"] = 1,
    ["/gl/chain"] = "_input lumakey mask_combine feedback",
    ["/gl/frame/enable"] = true, ["/gl/frame/to"] = "_input screen",
    ["/gl/flow/method"] = 2,
    ["/gl/lumakey/in"] = "_input", ["/gl/lumakey/luma"] = 1, ["/gl/lumakey/tol"] = 0.069,
    ["/gl/lumakey/fade"] = 0.113,
    ["/gl/motion/tol"] = 0.763, ["/gl/motion/fade"] = 0,
    ["/gl/mask_combine/a"] = "lumakey", ["/gl/mask_combine/b"] = "motion",
    ["/gl/feedback/in"] = "_input", ["/gl/feedback/fb"] = 1, ["/gl/feedback/displace/amt"] = 1,
    ["/gl/feedback/pregain/mask"] = "mask_combine",
    ["/gl/layer/1/enable"] = true, ["/gl/layer/1/tex"] = "feedback",
})

-- 2. names ------------------------------------------------------------------

do
    local p = gl.patch()
    p.layer(2, "camera", { mask_invert = 1 })
    p.frame{ drawRange_x = { 0, 1 } }
    p.defect{ min_depth = 3 }
    p.defect_dot{ radius = 2 }
    p.hull_filled{ color = { 1, 1, 1, 1 } }
    p.contour("camera", { invert = 1 })
    local s = p:settings()
    check("layer mask_invert", s["/gl/layer/2/mask/invert"], 1)
    check("layer 2 tex", s["/gl/layer/2/tex"], "camera")
    check("layer 2 enable", s["/gl/layer/2/enable"], true)
    check("frame drawRange_x", s["/gl/frame/drawRange/x"][2], 1)
    check("defect min_depth", s["/gl/defect/min_depth"], 3)
    check("defect is settings only", s["/gl/defect/enable"], nil)
    check("defect_dot radius", s["/gl/defect/dot/radius"], 2)
    check("defect_dot enable", s["/gl/defect/dot/enable"], true)
    check("hull_filled color", #s["/gl/hull/filled/color"], 4)
    check("contour tex", s["/gl/contour/tex"], "camera")
end

errcheck("hull filled_color names p.hull_filled",
    function() gl.patch().hull{ filled_color = { 1, 1, 1, 1 } } end,
    "p.hull has no setting 'filled_color'; it is p.hull_filled{ color = ... }")
errcheck("unknown setting lists the owner's settings",
    function() gl.patch().lumakey("camera", { nope = 1 }) end, "Its settings: fade, luma, mix, tol")

do
    gl_settings = {
        addresses = { "/gl/foo/enable", "/gl/foo/amt" },
        operations = { foo = { "enable" } },
    }
    local p = gl.patch()
    p.foo("camera", { amt = 1 })
    same("operation with an input named enable", p:settings(), {
        ["/gl/reset"] = 1, ["/gl/chain"] = "foo", ["/gl/foo/enable"] = "camera", ["/gl/foo/amt"] = 1,
    })
    errcheck("that input is not a setting",
        function() gl.patch().foo("camera", { enable = "camera" }) end, "pass it as an argument")

    gl_settings = { addresses = { "/gl/aa/b_c", "/gl/aa/b/c" } }
    errcheck("two addresses, one setting",
        function() gl.patch() end, "/gl/aa/b_c and /gl/aa/b/c")
    gl_settings = { addresses = { "/gl/x/y/enable", "/gl/x_y/z" } }
    errcheck("two prefixes, one owner",
        function() gl.patch() end, "/gl/x_y/z")
    gl_settings = real_settings()
end

-- 3. user operations --------------------------------------------------------

do
    gl_settings = {
        addresses = { "/gl/blend/top", "/gl/blend/bottom", "/gl/blend/amt", "/gl/noise/amt" },
        operations = { blend = { "top", "bottom" }, noise = {} },
    }
    local p = gl.patch()
    local t = p.target("_t")
    local n = p.noise{ amt = 0.5 }
    local b = p.blend(t, "camera", { amt = 2 })
    same("user operations", p:settings(), {
        ["/gl/reset"] = 1, ["/gl/chain"] = "_t noise blend",
        ["/gl/noise/amt"] = 0.5,
        ["/gl/blend/top"] = "_t", ["/gl/blend/bottom"] = "camera", ["/gl/blend/amt"] = 2,
    })
    check("noise returns an image", tostring(n), "noise")
    check("blend returns an image", tostring(b), "blend")
    local q = gl.patch()
    q.blend(q.target("_t"))
    check("optional second input left out", q:settings()["/gl/blend/bottom"], nil)
    errcheck("noise takes no image", function() gl.patch().noise("camera") end, "takes no image")
    errcheck("blend needs its first image", function() gl.patch().blend{ amt = 1 } end, "needs an image")
    errcheck("blend takes two images", function() gl.patch().blend("camera", "camera", "camera") end,
        "takes 2")
    gl_settings = real_settings()
end

-- 4. errors -----------------------------------------------------------------

errcheck("unknown operation", function() local _ = gl.patch().lumakeyy end, "p.lumakeyy is not")
errcheck("known list has layer", function() local _ = gl.patch().nothing end, "layer")
errcheck("p.layer_1", function() local _ = gl.patch().layer_1 end, "p.layer(1, image, ...)")
errcheck("unknown layer", function() gl.patch().layer(9, "camera") end, "no such layer")
errcheck("layer needs an image", function() gl.patch().layer(1) end, "needs an image")
errcheck("unknown setting on drawable", function() gl.patch().frame{ nope = 1 } end, "has no setting 'nope'")
errcheck("operation twice", function() local p = gl.patch() p.lumakey("camera") p.lumakey("camera") end,
    "made twice")
errcheck("drawable twice", function() local p = gl.patch() p.frame{} p.frame{} end, "made twice")
errcheck("settings-only twice", function() local p = gl.patch() p.flow{} p.flow{} end, "made twice")
errcheck("layer twice", function() local p = gl.patch() p.layer(1, "camera") p.layer(1, "camera") end,
    "p.layer(1) was made twice")
errcheck("target twice", function() local p = gl.patch() p.target("_a") p.target("_a") end,
    "made twice")
errcheck("motion twice", function() local p = gl.patch() p.motion{} p.motion{} end, "made twice")
errcheck("image from another patch", function() gl.patch().lumakey(gl.patch().target("_a")) end,
    "from another patch")
errcheck("image setting from another patch",
    function() gl.patch().layer(1, "camera", { mask = gl.patch().motion{} }) end, "from another patch")
errcheck("nil argument", function() local never; gl.patch().lumakey(never, { tol = 1 }) end,
    "argument 1 is nil (an image that was never made?)")
errcheck("nil argument in the middle", function() local never; gl.patch().mix("camera", never, {}) end,
    "argument 2 is nil")
errcheck("number argument", function() gl.patch().lumakey(5) end, "argument 1 is a number")
errcheck("string that is not a source", function() gl.patch().lumakey("webcam") end, "not an image")
errcheck("settings table not last", function() gl.patch().lumakey({}, "camera") end, "comes last")
errcheck("too many images", function() gl.patch().lumakey("camera", "camera") end, "takes 1")
errcheck("no image", function() gl.patch().lumakey() end, "needs an image for its input 'in'")
errcheck("motion takes no image", function() gl.patch().motion("camera") end, "takes no image")
errcheck("flow takes no image", function() gl.patch().flow("camera") end, "takes no image")
errcheck("drawable without tex takes no image", function() gl.patch().frame("camera") end, "takes no image")
errcheck("input as a setting", function() gl.patch().lumakey("camera", { ["in"] = "camera" }) end,
    "'in' is an input")
errcheck("tex as a setting", function() gl.patch().contour{ tex = "camera" } end, "'tex' is an input")
errcheck("image for a number setting",
    function() local p = gl.patch() p.lumakey("camera", { luma = p.motion{} }) end, "does not take an image")
errcheck("bad value type", function() gl.patch().lumakey("camera", { luma = {} , tol = print }) end,
    "setting 'tol' takes a number")
errcheck("bad list", function() gl.patch().lumakey("camera", { tol = { 1, "a" } }) end, "list of numbers")
errcheck("settings key that is not a name", function() gl.patch().lumakey("camera", { 1 }) end,
    "settings are named")
errcheck("feedback in takes only a target",
    function() gl.patch().feedback("camera") end, "takes only a target")
errcheck("feedback in, an operation image",
    function() local p = gl.patch() p.feedback(p.lumakey("camera")) end, "takes only a target")
errcheck("pregain_mask takes only a mask",
    function() local p = gl.patch() p.feedback(p.target("_a"), { pregain_mask = "camera" }) end,
    "'pregain_mask' takes only")
errcheck("fb_mask takes only a mask",
    function() local p = gl.patch() local t = p.target("_a") p.feedback(t, { fb_mask = t }) end,
    "'fb_mask' takes only")
errcheck("mask_combine takes only masks",
    function() local p = gl.patch() p.mask_combine(p.target("_a"), p.motion{}) end, "takes only")
errcheck("mask_combine rejects a plain source",
    function() gl.patch().mask_combine("camera", "cv_x") end, "input 'a' takes only")
errcheck("image setting given a number",
    function() gl.patch().layer(1, "camera", { mask = 1 }) end, "takes an image")
errcheck("target name", function() gl.patch().target("input") end, "not a target's name")
errcheck("target name case", function() gl.patch().target("_Input") end, "not a target's name")
errcheck("too many targets", function() local p = gl.patch() for i = 1, 9 do p.target("_t" .. i) end end, "limit of 8")
errcheck("to must be a target", function() gl.patch().frame{ to = "camera" } end, "`to` takes")
errcheck("to with an operation image",
    function() local p = gl.patch() p.frame{ to = p.lumakey("camera") } end, "`to` takes")
errcheck("to with an empty list", function() gl.patch().frame{ to = {} } end, "non-empty list")
errcheck("to with a target of another patch",
    function() gl.patch().frame{ to = gl.patch().target("_a") } end, "another patch")
errcheck("tex made after its target",
    function() local p = gl.patch() local t = p.target("_a") local k = p.lumakey(t) p.contour(k, { to = t }) end,
    "chain reads earlier entries only")
errcheck("tex is the target itself",
    function() local p = gl.patch() local t = p.target("_a") p.contour(t, { to = t }) end,
    "chain reads earlier entries only")
errcheck("layer mask made after its target",
    function() local p = gl.patch() local t = p.target("_a") local k = p.lumakey(t) p.layer(1, "camera", { mask = k, to = t }) end,
    "chain reads earlier entries only")
errcheck("p:frame", function() gl.patch():frame{} end, "takes a dot")
errcheck("p:target", function() local p = gl.patch() p:target("_a") end, "takes a dot")
errcheck("p:lumakey", function() local p = gl.patch() p:lumakey("camera") end, "takes a dot")
errcheck("p:layer", function() local p = gl.patch() p:layer(1, "camera") end, "takes a dot")
errcheck("p.settings()", function() local p = gl.patch() p.settings() end, "takes a colon")
errcheck("p.print()", function() local p = gl.patch() p.print() end, "takes a colon")

do -- the allowed counterparts of the order rule
    local p = gl.patch()
    local t = p.target("_a")
    local k = p.lumakey(t)
    local m = p.motion{}
    p.contour(m, { to = t })
    p.hull_filled("cv_x", { to = { t, "screen" } })
    p.layer(1, k, { to = "screen", mask = m })
    p.layer(2, t, { to = "screen" })
    check("showing an earlier image into a later target", true, true)
    local q = gl.patch()
    local a = q.target("_a")
    local b = q.target("_b")
    q.hull_filled(a, { to = b })
    check("tex from an earlier target", q:settings()["/gl/hull/filled/to"], "_b")
    local r = gl.patch()
    r.feedback(r.target("_a"), { pregain_mask = "cv_blob", fb_mask = r.motion{} })
    check("cv_ name as a mask", r:settings()["/gl/feedback/pregain/mask"], "cv_blob")
    check("motion as a mask", r:settings()["/gl/feedback/fb/mask"], "motion")
end

-- 5. no gl_settings ---------------------------------------------------------

do
    gl_settings = nil
    local p = sketch()
    check("no gl_settings: settings empty", next(p:settings()), nil)
    check("no gl_settings: any name", tostring(gl.patch().whatever{ x = 1 } == nil), "false")
    check("no gl_settings: tostring", tostring(p), "")
    gl_settings = real_settings()
end

-- 6. the rest ---------------------------------------------------------------

do
    local p = gl.patch()
    p.frame{ enable = false }
    check("enable = false wins", p:settings()["/gl/frame/enable"], false)

    local q = gl.patch()
    local t = q.target("_a")
    q.frame{ to = t }
    q.hull{ to = "screen" }
    q.minrect{ to = { "screen", t } }
    local s = q:settings()
    check("to: one target", s["/gl/frame/to"], "_a")
    check("to: screen", s["/gl/hull/to"], "screen")
    check("to: list", s["/gl/minrect/to"], "screen _a")

    check("empty patch chain", gl.patch():settings()["/gl/chain"], "")
    check("empty patch reset", gl.patch():settings()["/gl/reset"], 1)

    local r = sketch()
    local text = tostring(r)
    check("tostring first line", text:match("^[^\n]*"), '["/gl/chain"] = "_input lumakey mask_combine feedback",')
    check("tostring list", tostring((function()
        local x = gl.patch() x.hull_filled{ color = { 1, 1, 1, 1 } } return x end)()):find("{ 1, 1, 1, 1 }", 1, true) ~= nil, true)
    local lines = {}
    for line in text:gmatch("[^\n]+") do lines[#lines + 1] = line end
    local sorted = true
    for i = 3, #lines do if lines[i - 1] > lines[i] then sorted = false end end
    check("tostring rest sorted", sorted, true)
    check("p:print returns p", select(2, pcall(function()
        local out = io.stdout
        local x = gl.patch()
        local old = print
        print = function() end
        local back = x:print()
        print = old
        return back == x
    end)), true)

    local a, b = gl.patch(), gl.patch()
    a.frame{}
    check("a second patch starts empty", next(b:settings(), nil) ~= nil and b:settings()["/gl/frame/enable"], nil)

    gl_settings = { addresses = { "/gl/zed/enable", "/gl/zed/amt" } }
    local z = gl.patch()
    z.zed{ amt = 1 }
    check("a new gl_settings is picked up", z:settings()["/gl/zed/amt"], 1)
    errcheck("old names are gone", function() local _ = gl.patch().frame end, "p.frame is not")
    gl_settings = real_settings()
    local again = gl.patch()
    again.frame{}
    check("and back", again:settings()["/gl/frame/enable"], true)
end

-- 7. patch_code ---------------------------------------------------------------

do
    -- every /gl/ address at a default of its kind (what the app starts with, for this test)
    local function defaults()
        local t = { ["/gl/chain"] = "" }
        for _, addr in ipairs(addresses) do
            local kind = addr:match("([^/]+)$")
            local text = kind == "to" or kind == "tex" or kind == "in" or kind == "a" or kind == "b"
                or kind == "mask" or kind == "inputImage" or kind == "op"
            local flag = kind == "enable" or kind == "invert" or addr:match("/invert$") ~= nil
            t[addr] = text and "" or (flag and false or 0)
        end
        return t
    end
    local start = defaults()
    start["/gl/motion/fade"] = 0.5 -- so that a motion fade of 0 is a change
    local function with(changes, base)
        local t = {}
        for k, v in pairs(base or start) do t[k] = v end
        for k, v in pairs(changes) do t[k] = v end
        return t
    end

    -- Runs the code as a cue's init would; returns what it sends.
    local function run(code)
        local got
        local env = { require = require, output = { set = function(_, t) got = t end } }
        local f, err = load(code, "c", "t", env)
        if not f then error(err) end
        f()
        return got
    end

    -- the settings that `sent` holds must be `now`'s, and every change from start is sent or left
    local function agrees(name, now, code, left)
        local sent = run(code)
        local bad, in_left = {}, {}
        for _, a in ipairs(left) do in_left[a] = true end
        for addr, v in pairs(sent) do
            local a, b = v, now[addr]
            if type(a) == "table" then a, b = table.concat(a, ","), type(b) == "table" and table.concat(b, ",") or b end
            if addr ~= "/gl/reset" and tostring(a) ~= tostring(b) then bad[#bad + 1] = addr end
        end
        for addr, v in pairs(now) do
            if tostring(v) ~= tostring(start[addr]) and sent[addr] == nil and not in_left[addr] then
                bad[#bad + 1] = addr .. "(lost)"
            end
        end
        table.sort(bad)
        check(name .. ": the code sends what now holds", table.concat(bad, " "), "")
    end

    local picture = {
        ["/gl/chain"] = "_input lumakey mask_combine feedback",
        ["/gl/lumakey/in"] = "_input", ["/gl/lumakey/fade"] = 0.113, ["/gl/lumakey/luma"] = 1,
        ["/gl/lumakey/tol"] = 0.08,
        ["/gl/motion/fade"] = 0, ["/gl/motion/tol"] = 0.763,
        ["/gl/mask_combine/a"] = "lumakey", ["/gl/mask_combine/b"] = "motion",
        ["/gl/feedback/in"] = "_input", ["/gl/feedback/displace/amt"] = 1, ["/gl/feedback/fb"] = 1,
        ["/gl/feedback/pregain/mask"] = "mask_combine",
        ["/gl/flow/method"] = 2,
        ["/gl/frame/enable"] = true, ["/gl/frame/to"] = "_input screen",
        ["/gl/layer/1/enable"] = true, ["/gl/layer/1/tex"] = "feedback",
    }
    local now = with(picture)
    local was = with({ ["/gl/lumakey/tol"] = 0.069 }, now)
    local code, left = gl.patch_code(now, start, was)
    check("picture: nothing left", table.concat(left, " "), "")
    agrees("picture", now, code, left)
    check("picture: exact text", code, [[
local p = require("lib.gl").patch()
local _input = p.target("_input")
local lumakey = p.lumakey(_input, { fade = 0.113, luma = 1, tol = 0.08 }) -- tol was 0.069
local motion = p.motion{ fade = 0, tol = 0.763 }
local mask_combine = p.mask_combine(lumakey, motion)
local feedback = p.feedback(_input, { displace_amt = 1, fb = 1, pregain_mask = mask_combine })
p.flow{ method = 2 }
p.frame{ to = { _input, "screen" } }
p.layer(1, feedback)
output:set(p:settings())
]])
    check("picture: motion is written before mask_combine",
        tostring(code:find("local motion", 1, true) < code:find("local mask_combine", 1, true)), "true")

    local nocode = gl.patch_code(now, start, nil)
    check("no was: no marks", tostring(nocode:find("was", 1, true)), "nil")

    -- equal to start, different from was: written and marked
    local now2 = with({ ["/gl/lumakey/in"] = "_input", ["/gl/chain"] = "_input lumakey",
                        ["/gl/lumakey/tol"] = 0 })
    local was2 = with({ ["/gl/lumakey/tol"] = 0.5 }, now2)
    local code2, left2 = gl.patch_code(now2, start, was2)
    check("back at start but off was: tol written", tostring(code2:find("tol = 0", 1, true) ~= nil), "true")
    check("back at start but off was: marked", tostring(code2:find("-- tol was 0.5", 1, true) ~= nil), "true")
    check("back at start but off was: nothing left", table.concat(left2, " "), "")

    -- the chain changed: both chains, under the patch's first line
    local function head(chain, was_chain)
        local n = with({ ["/gl/lumakey/in"] = "_input", ["/gl/chain"] = chain, ["/gl/flow/method"] = 2 })
        local c = gl.patch_code(n, start, with({ ["/gl/chain"] = was_chain }, n))
        local comments = {}
        for line in c:match("^local p = [^\n]*\n(.*)$"):gmatch("([^\n]*)\n") do
            if line:sub(1, 2) ~= "--" then break end
            comments[#comments + 1] = line .. "\n"
        end
        return table.concat(comments)
    end
    check("the chain changed: was and now", head("_input lumakey", "_input feedback"),
        "-- the chain changed since the cue started:\n--   was: _input feedback\n--   now: _input lumakey\n")
    check("the chain changed: from empty", head("_input lumakey", ""),
        "-- the chain changed since the cue started:\n--   was: (empty)\n--   now: _input lumakey\n")
    check("the chain changed: to empty", head("", "_input lumakey"),
        "-- the chain changed since the cue started:\n--   was: _input lumakey\n--   now: (empty)\n")
    check("the chain is the same: no lines", head("_input lumakey", "_input lumakey"), "")

    -- nothing changed
    local c0, l0 = gl.patch_code(start, start, start)
    check("nothing changed: no code", c0, "")
    check("nothing changed: nothing left", #l0, 0)

    -- a changed setting of an operation not in the chain
    local now3 = with({ ["/gl/chain"] = "_input lumakey", ["/gl/lumakey/in"] = "_input",
                        ["/gl/rgb_split/amount"] = 0.4 })
    local code3, left3 = gl.patch_code(now3, start, nil)
    check("operation not in the chain: left", table.concat(left3, " "), "/gl/rgb_split/amount")
    check("operation not in the chain: not in the code", tostring(code3:find("rgb_split", 1, true)), "nil")
    agrees("operation not in the chain", now3, code3, left3)

    -- a mask that is not an image of this patch
    local now4 = with({ ["/gl/chain"] = "_input feedback", ["/gl/feedback/in"] = "_input",
                        ["/gl/feedback/fb"] = 1, ["/gl/feedback/pregain/mask"] = "nothing_here" })
    local code4, left4 = gl.patch_code(now4, start, nil)
    check("a mask that is no image: left", table.concat(left4, " "), "/gl/feedback/pregain/mask")
    check("a mask that is no image: not in the call", tostring(code4:find("pregain_mask", 1, true)), "nil")
    agrees("a mask that is no image", now4, code4, left4)

    -- a frame `to` naming an unknown target
    local now5 = with({ ["/gl/frame/enable"] = true, ["/gl/frame/to"] = "_nowhere" })
    local code5, left5 = gl.patch_code(now5, start, nil)
    check("an unknown frame target: left", table.concat(left5, " "), "/gl/frame/to")
    agrees("an unknown frame target", now5, code5, left5)

    -- a tuned layer with no tex
    local now6 = with({ ["/gl/layer/1/enable"] = true, ["/gl/layer/1/color"] = 0.5 })
    local code6, left6 = gl.patch_code(now6, start, nil)
    check("a layer with no tex: left whole", table.concat(left6, " "),
        "/gl/layer/1/color /gl/layer/1/enable")
    check("a layer with no tex: not in the code", tostring(code6:find("layer", 1, true)), "nil")

    -- an unknown name in the chain
    local now7 = with({ ["/gl/chain"] = "_input nonsense", ["/gl/lumakey/tol"] = 0.3 })
    local code7, left7 = gl.patch_code(now7, start, nil)
    check("an unknown chain name: no code", code7, "")
    check("an unknown chain name: every changed address left", table.concat(left7, " "),
        "/gl/chain /gl/lumakey/tol")
end

-- 8. types_code ---------------------------------------------------------------

do
    gl_settings = real_settings()
    local function has(text, piece) return text:find(piece, 1, true) ~= nil end
    local function line_of(text, piece)
        for line in text:gmatch("[^\n]+") do
            if has(line, piece) then return line end
        end
        return ""
    end

    local function info_with(extra_settings, sources, descriptions)
        local settings = {
            ["/gl/lumakey/fade"] = { type = "float", min = 0, max = 1, start = 0,
                description = "Luma range over which the value rises to 1 (0 = a hard edge)." },
            ["/gl/lumakey/luma"] = { type = "float", min = 0, max = 1, start = 0, description = "The luma keyed out." },
            ["/gl/lumakey/mix"] = { type = "float", min = 0, max = 1, start = 1, description = "Amount of key." },
            ["/gl/lumakey/tol"] = { type = "float", min = 0, max = 1, start = 0.1, description = "Luma distance." },
            ["/gl/lumakey/in"] = { type = "string", start = "", description = "image" },
            ["/gl/frame/enable"] = { type = "bool", start = true, description = "Draws it." },
            ["/gl/frame/to"] = { type = "string", start = "screen", description = "Where." },
            ["/gl/frame/vignette/xyr"] = { type = "float[]", start = { 0.5, 0.5, 1 }, description = "Centre and radius." },
            ["/gl/contour/tex"] = { type = "string", start = "", description = "image" },
            ["/gl/contour/color"] = { type = "color", start = { 1, 0.5, 1, 0.2 }, description = "Colour." },
            ["/gl/mask_combine/op"] = { type = "string", start = "multiply", choices = { "multiply", "min", "", "max" },
                description = "How." },
            ["/gl/feedback/pregain/mask"] = { type = "string", start = "", choices = { "a" }, description = "Mask." },
            ["/gl/mix/amount/mask"] = { type = "string", start = "", description = "Mask." },
            ["/gl/layer/1/mask"] = { type = "string", start = "cv_basic", description = "Layer 1 mask." },
            ["/gl/layer/2/mask"] = { type = "string", start = "", description = "Layer 2 mask." },
            ["/gl/rgb_split/amount"] = { type = "float", min = 0, max = 1, start = 0.5,
                description = "Line one\nline   two\twith \"quotes\"." },
        }
        for k, v in pairs(extra_settings or {}) do settings[k] = v end
        return { settings = settings, sources = sources or { "camera", "camera_0", "cv_basic", "cv_flow" },
                 descriptions = descriptions or { rgb_split = "Splits the colour channels." } }
    end

    local text = gl.types_code(info_with())
    check("types: compiles", tostring((loadstring or load)(text:gsub("^%-%-%-@meta\n", "")) ~= nil), "true")
    check("types: lumakey field", line_of(text, "---@field fade?"),
        "---@field fade? number  Luma range over which the value rises to 1 (0 = a hard edge). · 0..1 · start 0")
    check("types: lumakey start 0.1", line_of(text, "---@field tol?"),
        "---@field tol? number  Luma distance. · 0..1 · start 0.1")
    local lumakey_class = text:match("---@class %(exact%) GlArgs%.lumakey\n(.-)\n\n")
    check("types: lumakey has no in", tostring(has(lumakey_class, "field in") or has(lumakey_class, '"in"')), "false")
    check("types: lumakey has 4 fields", select(2, lumakey_class:gsub("---@field", "")), 4)
    local contour_class = text:match("---@class %(exact%) GlArgs%.contour\n(.-)\n\n")
    check("types: contour has no tex", tostring(has(contour_class, "field tex")), "false")
    check("types: contour colour", line_of(contour_class, "color?"), "---@field color? number[]  Colour. · start { 1, 0.5, 1, 0.2 }")
    check("types: contour image? takes its args", has(text, "---@param image? GlImage|GlSource|GlArgs.contour"), true)
    for n = 1, 4 do
        check("types: layer class " .. n, has(text, "---@class (exact) GlArgs.layer_" .. n .. "\n"), true)
        check("types: layer overload " .. n,
            has(text, ("---@overload fun(n: %d, image: GlImage|GlSource, settings?: GlArgs.layer_%d)"):format(n, n)), true)
    end
    check("types: layer n", has(text, "---@param n 1|2|3|4"), true)
    check("types: layer 1 mask start a source", line_of(text:match("GlArgs%.layer_1\n(.-)\n\n"), "mask?"),
        '---@field mask? GlImage|GlSource  Layer 1 mask. · start "cv_basic"')
    check("types: layer 2 mask no start", line_of(text:match("GlArgs%.layer_2\n(.-)\n\n"), "mask?"),
        "---@field mask? GlImage|GlSource  Layer 2 mask.")
    check("types: feedback pregain_mask", line_of(text, "---@field pregain_mask?"),
        "---@field pregain_mask? GlMask|GlMaskSource  Mask.")
    check("types: feedback input a target", has(text, "---@param image GlTarget\n---@param settings? GlArgs.feedback"), true)
    check("types: mix amount_mask", line_of(text, "---@field amount_mask?"),
        "---@field amount_mask? GlImage|GlSource  Mask.")
    check("types: mix b takes the table", has(text, "---@param b? GlImage|GlSource|GlArgs.mix"), true)
    check("types: mask_combine op choices", line_of(text, "---@field op?"),
        '---@field op? "multiply"|"min"|"max"  How. · start "multiply"')
    check("types: mask_combine returns a mask", has(text, "---@return GlMask\nfunction GlPatchDefs.mask_combine("), true)
    check("types: bool", line_of(text:match("GlArgs%.frame\n(.-)\n\n"), "enable?"),
        "---@field enable? boolean|0|1  Draws it. · start true")
    check("types: image setting '' start", line_of(text, "---@field mask?"):find("start", 1, true) == nil, false)
    check("types: frame to", line_of(text:match("GlArgs%.frame\n(.-)\n\n"), "to?"),
        '---@field to? GlTo  Where. · start "screen"')
    local frame_doc = text:match("(%-%-%-```lua\n%-%-%-p%.frame.-%-%-%-```)")
    check("types: frame call has no enable", tostring(has(frame_doc, "enable")), "false")
    check("types: frame call has to", has(frame_doc, 'to = "screen"'), true)
    local wide = info_with({
        ["/gl/frame/brightness"] = { type = "float", start = 0.123456, description = "b" },
        ["/gl/frame/contrast"] = { type = "float", start = 0.123456, description = "b" },
        ["/gl/frame/gamma"] = { type = "float", start = 0.123456, description = "b" },
        ["/gl/frame/saturation"] = { type = "float", start = 0.123456, description = "b" },
        ["/gl/frame/order"] = { type = "float", start = 0.123456, description = "b" },
        ["/gl/frame/drawRange/x"] = { type = "float[]", start = { 0, 1 }, description = "b" },
    })
    local wrapped = gl.types_code(wide):match("(%-%-%-```lua\n%-%-%-p%.frame.-%-%-%-```)")
    check("types: frame call wrapped", select(2, wrapped:gsub("\n", "\n")) > 2, true)
    check("types: continuation indent", has(wrapped, "\n---    "), true)
    for line in gl.types_code(wide):gmatch("[^\n]+") do
        if #line > 80 and line:match("^%-%-%-    ") then check("types: wrapped line too long", line, "<=80") end
    end
    check("types: user operation description", has(text, "--- Splits the colour channels."), true)
    check("types: description folded", line_of(text, "---@field amount?  ") ~= "" or
        has(text, 'Line one line two with "quotes".'), true)
    check("types: builtin description", has(text, "--- A mask from an image's luma"), true)
    check("types: GlMaskSource lists cv_ only",
        text:match("GlMaskSource\n(.-)\n\n"), '---| "cv_basic"\n---| "cv_flow"')
    check("types: GlSource in order", text:match("---@alias GlSource\n(.-)\n\n"),
        '---| "camera"\n---| "camera_0"\n---| "cv_basic"\n---| "cv_flow"')
    check("types: no cv sources", has(gl.types_code(info_with(nil, { "camera" })), "---@alias GlMaskSource GlMask\n"), true)

    -- one input: the keyword `in` is `image`; two: the names
    check("types: lumakey param", has(text, "function GlPatchDefs.lumakey(image, settings) end"), true)
    check("types: mix params", has(text, "function GlPatchDefs.mix(a, b, settings) end"), true)
    check("types: motion", has(text, "function GlPatchDefs.motion(settings) end"), true)
    check("types: layer function", has(text, "function GlPatchDefs.layer(n, image, settings) end"), true)

    -- deterministic
    local reordered = info_with()
    local again = {}
    for i = #reordered.sources, 1, -1 do again[#again + 1] = reordered.sources[i] end
    check("types: the same info, the same text", gl.types_code(info_with()) == gl.types_code(info_with()), true)
    local g2 = real_settings()
    local reversed = {}
    for i = #g2.addresses, 1, -1 do reversed[#reversed + 1] = g2.addresses[i] end
    g2.addresses = reversed
    gl_settings = g2
    check("types: addresses in another order, the same text", gl.types_code(info_with()), text)

    -- a keyword key, an owner that cannot be named, an owner named settings
    local g3 = real_settings()
    for _, a in ipairs({ "/gl/odd/enable", "/gl/odd/end", "/gl/odd/ok", "/gl/settings/enable",
                         "/gl/settings/x", "/gl/print/enable", "/gl/my-op/enable", "/gl/my-op/x" }) do
        g3.addresses[#g3.addresses + 1] = a
    end
    gl_settings = g3
    local t3 = gl.types_code(info_with())
    check("types: keyword key", has(t3, '---@field ["end"]? any'), true)
    check("types: plain key after it", has(t3, "---@field ok? any"), true)
    check("types: owner settings left out", has(t3, "GlArgs.settings"), false)
    check("types: owner print left out", has(t3, "GlArgs.print"), false)
    check("types: owner my-op left out", has(t3, "my-op"), false)

    gl_settings = nil
    local ok, err = pcall(gl.types_code, info_with())
    check("types: no gl_settings is an error", tostring(not ok and tostring(err):find("no gl_settings", 1, true) ~= nil), "true")
    gl_settings = real_settings()
end

if fails > 0 then
    print(("\n%d FAILED"):format(fails))
    os.exit(1)
end
print("\nall ok")
