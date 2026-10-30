-- https://gizma.com/easing/
-- File: lib/easing.lua
-- A collection of standard easing functions.
-- Based on https://gizma.com/easing/

local pow = math.pow
local sin = math.sin
local cos = math.cos
local PI = math.pi
local sqrt = math.sqrt
local abs = math.abs
local asin = math.asin

--- An easing: maps phase 0..1 to eased 0..1. Accepted wherever an `ease` is
--- taken (Sequencer `_ease`/`ease`, Phrase:resample); names as strings are not.
---@alias EasingFn fun(t: number): number
local ease = {}

---@type EasingFn
ease.none = function(t)
    return 0;
end

---@type EasingFn
ease.linear = function(t)
    return t;
end

---@type EasingFn
ease.inSine = function(t)
    return sin(1.5707963 * t);
end

---@type EasingFn
ease.outSine = function(t)
    return sin((t * PI) * 0.5)
end

---@type EasingFn
ease.inOutSine = function(t)
    return -(cos(PI * t) - 1) / 2;

end

---@type EasingFn
ease.inQuad = function(t)
    return t * t;
end

---@type EasingFn
ease.outQuad = function(x)
    return 1 - (1 - x) * (1 - x);
end

---@type EasingFn
ease.inOutQuad = function(t)
    return t < 0.5 and 2 * t * t or 1 - pow(-2 * t + 2, 2) / 2;
end

---@type EasingFn
ease.inCubic = function(t)
    return t * t * t;
end

---@type EasingFn
ease.outCubic = function(t)
    return 1 - pow(1 - t, 3);
end

---@type EasingFn
ease.inOutCubic = function(t)
    return t < 0.5 and 4 * t * t * t or 1 - pow(-2 * t + 2, 3) / 2;
end

---@type EasingFn
ease.inQuart = function(t)
    return t * t * t * t;
end

---@type EasingFn
ease.outQuart = function(t)
    return 1 - pow(1 - t, 4);
end

---@type EasingFn
ease.inOutQuart = function(x)
    return x < 0.5 and 8 * x * x * x * x or 1 - pow(-2 * x + 2, 4) / 2;
end

---@type EasingFn
ease.inQuint = function(x)
    return x * x * x * x * x;
end

---@type EasingFn
ease.outQuint = function(x)
    return 1 - pow(1 - x, 5);
end

---@type EasingFn
ease.inOutQuint = function(x)
    return x < 0.5 and 16 * x * x * x * x * x or 1 - pow(-2 * x + 2, 5) / 2;
end

---@type EasingFn
ease.inExpo = function(x)
    return x == 0 and 0 or pow(2, 10 * x - 10);
end

---@type EasingFn
ease.outExpo = function(x)
    return x == 1 and 1 or 1 - pow(2, -10 * x);
end

---@type EasingFn
ease.inOutExpo = function(x)
    return x == 0 and 0 or
            (x == 1 and 1 or
                    (x < 0.5 and pow(2, 20 * x - 10) / 2 or (2 - pow(2, -20 * x + 10)) / 2))
end

---@type EasingFn
ease.inCirc = function(x)
    return 1 - sqrt(1 - pow(x, 2));
end

---@type EasingFn
ease.outCirc = function(x)
    return sqrt(1 - pow(x - 1, 2));
end

---@type EasingFn
ease.inOutCirc = function(x)
    return x < 0.5
        and (1 - sqrt(1 - pow(2 * x, 2))) / 2
        or (sqrt(1 - pow(-2 * x + 2, 2)) + 1) / 2;
end

---@type EasingFn
ease.inBack = function(x)
    local c1 = 1.70158;
    local c3 = c1 + 1;
    return c3 * x * x * x - c1 * x * x;
end

---@type EasingFn
ease.outBack = function(x)
    local c1 = 1.70158;
    local c3 = c1 + 1;
    return 1 + c3 * pow(x - 1, 3) + c1 * pow(x - 1, 2);end

---@type EasingFn
ease.inOutBack = function(x)
    local c1 = 1.70158;
    local c2 = c1 * 1.525;
    return x < 0.5
        and (pow(2 * x, 2) * ((c2 + 1) * 2 * x - c2)) / 2
        or (pow(2 * x - 2, 2) * ((c2 + 1) * (x * 2 - 2) + c2) + 2) / 2;
end

---@type EasingFn
ease.inElastic = function(x)
    local c4 = (2 * PI) / 3;
    return x == 0
    and 0
        or (x == 1 and 1 or -pow(2, 10 * x - 10) * sin((x * 10 - 10.75) * c4))
end

---@type EasingFn
ease.outElastic = function(x)
    local c4 = (2 * PI) / 3;
    return x == 0 and 0 or (x == 1 and 1 or pow(2, -10 * x) * sin((x * 10 - 0.75) * c4) + 1)
end

---@type EasingFn
ease.inOutElastic = function(x)
    local c5 = (2 * PI) / 4.5;
    return x == 0 and 0 or (x == 1 and 1 or (x < 0.5
            and -(pow(2, 20 * x - 10) * sin((20 * x - 11.125) * c5)) / 2
            or (pow(2, -20 * x + 10) * sin((20 * x - 11.125) * c5)) / 2 + 1 ))
end

---@type EasingFn
ease.outBounce = function(x)
    local n1 = 7.5625;
    local d1 = 2.75;
    if (x < 1 / d1) then
        return n1 * x * x;
    elseif (x < 2 / d1) then
        x = x - 1.5 / d1
        return n1 * x * x + 0.75;
    elseif (x < 2.5 / d1) then
        x = x - 2.25 / d1
        return n1 * x * x + 0.9375;
    else
        x = x - 2.625 / d1
        return n1 * x * x + 0.984375;
    end
end

---@type EasingFn
ease.inBounce = function(x)
    return 1 - ease.outBounce(1 - x);
end

---@type EasingFn
ease.inOutBounce = function(x)
    return x < 0.5 and (1 - ease.outBounce(1 - 2 * x)) / 2
            or (1 + ease.outBounce(2 * x - 1)) / 2;
end

return ease