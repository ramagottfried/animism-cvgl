-- lib.sc.rbj: RBJ Audio-EQ-Cookbook biquad coefficients, for the raw-coefficient
-- SynthDefs `biquad` and `biquadCascade` (SuperCollider synths/biquad.scd).
--
--     local rbj = require("lib.sc.rbj")
--     d.biquad(rbj.lowpass(200, 0.707), { name = "lp", to = "mainPre" })
--
-- A port of the BiquadCoefs UGen's C++ (ugens/source/BiquadCoefs/
-- BiquadCoefs.cpp in the SuperCollider repo), which is the source of truth;
-- synths/biquadRBJ.scd runs that UGen in the def. Same type numbers, same
-- hz/q guards (hz clipped to [1, sr/2], q = |q|, 0 -> 1e-7). Coefficients are
-- a0-normalised and a1/a2 are NOT negated (ClippingBiquad's recurrence
-- y = b0*x + b1*x1 + b2*x2 - a1*y1 - a2*y2).
--
-- Not returned: BiquadCoefs' sixth output `amp` (sqrt of the dB gain for the
-- non-peak/shelf types, 1 otherwise), because the raw biquad bodies have no
-- level control to take it. The shelves take q as BiquadCoefs does
-- (beta = sqrt(A) / q), not the cookbook's shelf slope S; the synth-inspector's
-- tools/synth-inspector/public/rbj-cookbook.js computes the same.
--
-- Pure and stateless: nothing to reset when a cue reloads.

local rbj = {}

rbj.LOWPASS = 0
rbj.HIGHPASS = 1
rbj.BANDPASS_SKIRT = 2 -- constant skirt gain
rbj.BANDPASS_PEAK = 3 -- constant 0 dB peak
rbj.NOTCH = 4
rbj.ALLPASS = 5
rbj.PEAK = 6
rbj.LOWSHELF = 7
rbj.HIGHSHELF = 8

--- Server sample rate assumed when a call does not give one (the Lua side has
--- no way to ask the server).
rbj.DEFAULT_SR = 48000

---@class RbjCoeffs
---@field b0 number
---@field b1 number
---@field b2 number
---@field a1 number
---@field a2 number

---@param t integer  rbj.LOWPASS .. rbj.HIGHSHELF
---@param freq number  Hz; absolute value, clipped to [1, sr/2]
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param gainDb number  gain in dB
---@param sr number  sample rate in Hz
---@return RbjCoeffs
local function coeffs(t, freq, q, gainDb, sr)
    local hz = math.min(math.max(math.abs(freq), 1), sr / 2)
    q = math.abs(q)
    if q == 0 then q = 0.0000001 end
    local omega = 2 * math.pi * hz / sr
    local sin0, cos0 = math.sin(omega), math.cos(omega)
    local alpha = sin0 / (2 * q)
    local b0, b1, b2, a0, a1, a2 = 0, 0, 0, 1, 0, 0
    local A, beta

    if t == rbj.LOWPASS then
        b0, b1, b2 = (1 - cos0) / 2, 1 - cos0, (1 - cos0) / 2
        a0, a1, a2 = 1 + alpha, -2 * cos0, 1 - alpha
    elseif t == rbj.HIGHPASS then
        b0, b1, b2 = (1 + cos0) / 2, -(1 + cos0), (1 + cos0) / 2
        a0, a1, a2 = 1 + alpha, -2 * cos0, 1 - alpha
    elseif t == rbj.BANDPASS_SKIRT then
        b0, b1, b2 = q * alpha, 0, -q * alpha
        a0, a1, a2 = 1 + alpha, -2 * cos0, 1 - alpha
    elseif t == rbj.BANDPASS_PEAK then
        b0, b1, b2 = alpha, 0, -alpha
        a0, a1, a2 = 1 + alpha, -2 * cos0, 1 - alpha
    elseif t == rbj.NOTCH then
        b0, b1, b2 = 1, -2 * cos0, 1
        a0, a1, a2 = 1 + alpha, -2 * cos0, 1 - alpha
    elseif t == rbj.ALLPASS then
        b0, b1, b2 = 1 - alpha, -2 * cos0, 1 + alpha
        a0, a1, a2 = 1 + alpha, -2 * cos0, 1 - alpha
    elseif t == rbj.PEAK then
        A = 10 ^ (gainDb / 40)
        b0, b1, b2 = 1 + alpha * A, -2 * cos0, 1 - alpha * A
        a0, a1, a2 = 1 + alpha / A, -2 * cos0, 1 - alpha / A
    elseif t == rbj.LOWSHELF then
        A = 10 ^ (gainDb / 40)
        beta = math.sqrt(A) / q
        b0 = A * ((A + 1) - (A - 1) * cos0 + beta * sin0)
        b1 = 2 * A * ((A - 1) - (A + 1) * cos0)
        b2 = A * ((A + 1) - (A - 1) * cos0 - beta * sin0)
        a0 = (A + 1) + (A - 1) * cos0 + beta * sin0
        a1 = -2 * ((A - 1) + (A + 1) * cos0)
        a2 = (A + 1) + (A - 1) * cos0 - beta * sin0
    elseif t == rbj.HIGHSHELF then
        A = 10 ^ (gainDb / 40)
        beta = math.sqrt(A) / q
        b0 = A * ((A + 1) + (A - 1) * cos0 + beta * sin0)
        b1 = -2 * A * ((A - 1) + (A + 1) * cos0)
        b2 = A * ((A + 1) + (A - 1) * cos0 - beta * sin0)
        a0 = (A + 1) - (A - 1) * cos0 + beta * sin0
        a1 = 2 * ((A - 1) - (A + 1) * cos0)
        a2 = (A + 1) - (A - 1) * cos0 - beta * sin0
    else
        error("rbj: unknown filter type " .. tostring(t), 2)
    end

    return { b0 = b0 / a0, b1 = b1 / a0, b2 = b2 / a0, a1 = a1 / a0, a2 = a2 / a0 }
end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param sr? number default rbj.DEFAULT_SR
---@return RbjCoeffs
function rbj.lowpass(freq, q, sr) return coeffs(rbj.LOWPASS, freq, q, 0, sr or rbj.DEFAULT_SR) end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param sr? number  sample rate in Hz (default `rbj.DEFAULT_SR`)
---@return RbjCoeffs
function rbj.highpass(freq, q, sr) return coeffs(rbj.HIGHPASS, freq, q, 0, sr or rbj.DEFAULT_SR) end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param sr? number  sample rate in Hz (default `rbj.DEFAULT_SR`)
---@return RbjCoeffs
function rbj.bandpassSkirt(freq, q, sr) return coeffs(rbj.BANDPASS_SKIRT, freq, q, 0, sr or rbj.DEFAULT_SR) end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param sr? number  sample rate in Hz (default `rbj.DEFAULT_SR`)
---@return RbjCoeffs
function rbj.bandpassPeak(freq, q, sr) return coeffs(rbj.BANDPASS_PEAK, freq, q, 0, sr or rbj.DEFAULT_SR) end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param sr? number  sample rate in Hz (default `rbj.DEFAULT_SR`)
---@return RbjCoeffs
function rbj.notch(freq, q, sr) return coeffs(rbj.NOTCH, freq, q, 0, sr or rbj.DEFAULT_SR) end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param sr? number  sample rate in Hz (default `rbj.DEFAULT_SR`)
---@return RbjCoeffs
function rbj.allpass(freq, q, sr) return coeffs(rbj.ALLPASS, freq, q, 0, sr or rbj.DEFAULT_SR) end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param gainDb number gain
---@param sr? number  sample rate in Hz (default `rbj.DEFAULT_SR`)
---@return RbjCoeffs
function rbj.peak(freq, q, gainDb, sr) return coeffs(rbj.PEAK, freq, q, gainDb, sr or rbj.DEFAULT_SR) end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param gainDb number gain
---@param sr? number  sample rate in Hz (default `rbj.DEFAULT_SR`)
---@return RbjCoeffs
function rbj.lowshelf(freq, q, gainDb, sr) return coeffs(rbj.LOWSHELF, freq, q, gainDb, sr or rbj.DEFAULT_SR) end

---@param freq number Hz
---@param q number  Q; absolute value used, 0 becomes 1e-7
---@param gainDb number gain
---@param sr? number  sample rate in Hz (default `rbj.DEFAULT_SR`)
---@return RbjCoeffs
function rbj.highshelf(freq, q, gainDb, sr) return coeffs(rbj.HIGHSHELF, freq, q, gainDb, sr or rbj.DEFAULT_SR) end

--- Flattens a list of coefficient tables into biquadCascade's args
--- (b0_0, b1_0, b2_0, a1_0, a2_0, b0_1, ...). Band 0 is the first entry; the
--- def has 8 bands, unlisted ones stay identity.
---@param list RbjCoeffs[]  band 0 first; at most 8 entries
---@return table<string, number>
function rbj.cascade(list)
    assert(#list <= 8, "rbj.cascade: biquadCascade has 8 bands, got " .. #list)
    local out = {}
    for i, c in ipairs(list) do
        local k = i - 1
        out["b0_" .. k], out["b1_" .. k], out["b2_" .. k] = c.b0, c.b1, c.b2
        out["a1_" .. k], out["a2_" .. k] = c.a1, c.a2
    end
    return out
end

return rbj
