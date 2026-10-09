-- Prints rbj.lua's coefficients, one row per case, for test_biquad_rbj.scd.
-- usage: luajit rbj_probe.lua <repo root> <sr> <type,hz,q,gainDb> ...
package.path = arg[1] .. "/lua-lib/?.lua;" .. package.path
local rbj = require("lib.sc.rbj")
local fn = { [0] = "lowpass", "highpass", "bandpassSkirt", "bandpassPeak", "notch", "allpass",
    "peak", "lowshelf", "highshelf" }
local sr = tonumber(arg[2])
for i = 3, #arg do
    local t, hz, q, g = arg[i]:match("([^,]+),([^,]+),([^,]+),([^,]+)")
    t, hz, q, g = tonumber(t), tonumber(hz), tonumber(q), tonumber(g)
    local f = rbj[fn[t]]
    local r
    if t >= 6 then r = f(hz, q, g, sr) else r = f(hz, q, sr) end
    print(string.format("%.12g %.12g %.12g %.12g %.12g", r.b0, r.b1, r.b2, r.a1, r.a2))
end
