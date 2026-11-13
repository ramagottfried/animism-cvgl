-- File: lib/Lookup.lua
-- A faithful, standalone port of the PhraseLookup UGen's evaluation core
-- (ugens/source/PhraseLookup/PhraseLookup.cpp's XYStep) plus the Bezier
-- segment/solve machinery it shares with BezierEnv/BezierXY
-- (ugens/source/Bezier/BezierCore.hpp). See
-- ugens/source/PhraseLookup/phase3-lua-lookup-plan.md for the full spec.
--
-- PORTING NOTES -- read these before changing anything below
--
--   * 1-BASED INDICES THROUGHOUT, diverging from the UGen's 0-based ones.
--     `stepIndex` in the result table is 1-based: segment `i` runs between
--     points `i` and `i+1` in `x`/`y` (or Bezier control block `i`), so
--     `y[r.stepIndex]` works directly the way a Sequence read's `stepIndex` already
--     does. The UGen's `len==1` case reports stepIndex 0 (0-based "no
--     segment" sentinel); ported here it is stepIndex 1, since 1 is the
--     only valid 1-based point index. `len==0`/no-table/Bezier-with-no-
--     segments keep stepIndex 0 as the "nothing selected" sentinel in both
--     bases, matching `mode = "none"`.
--   * WRAP RANGE ASYMMETRY, and it is intentional, not a bug: XY loop mode
--     wraps `phase` into `[0, maxPhase)` where `maxPhase = x[len]` -- real
--     units, whatever `x` is measured in. Bezier loop mode wraps into
--     `[0, 1)` because its segment-edge table is normalized to sum to 1.
--     `delta` follows the same split: an XY `delta` is a real span in
--     `x`'s units, a Bezier `delta` is a duration *ratio*.
--   * LUA IS DOUBLE-PRECISION throughout; the UGen is float32. Ported
--     assertions need a tolerance (the spec's own verify script uses
--     1e-4 for the Bezier case) -- do not expect bit-exact agreement.
--   * TWO DELIBERATE DIVERGENCES FROM MAX'S `o.lookup~`: no Max-style
--     curve pre-warp is applied anywhere here, and `c` is indexed BY
--     SEGMENT (`c[i]` shapes the whole i'th span), matching SC's
--     `Env(levels, times, curves)` convention rather than `o.lookup~`'s
--     per-destination-point one.
--   * `x`/`y`/`c` are re-read LIVE on every `at()` call -- mutating
--     `lk.x` in place takes effect on the very next call, mirroring how
--     the UGen re-reads `buf->data` every sample. The Bezier segment-edge table is
--     the one exception: it is cached, and only rebuilt by `new`/`set`/
--     `reload` -- never by `at()` -- because it is a normalized prefix
--     sum, not a plain re-read. This asymmetry is the UGen's own and is
--     deliberate; don't "fix" it into symmetry.
--   * THE STEP QUEUE HAS TWO MODES over one crossing mechanism, and only
--     runs in stepped mode (`interp == 0`) -- an interpolating sweep is
--     already traversing the intervening values call by call, so nothing
--     went unheard. `queueMode = "stream"` is the UGen's own: a ring of
--     indices, ONE popped per `at()` call, so the live result lags by
--     however many are pending. `queueMode = "burst"` never lags -- `at()`
--     returns the live landing segment and `crossed` lists what was
--     skipped. Both are bit-for-bit the no-queue output until a step is
--     genuinely skipped.
--   * A `bezier` TABLE IS READ TWO WAYS, and `path_mode` says which --
--     the same split as the BezierEnv/BezierXY UGen pair. `"env"` (the
--     default) is BezierEnv: x is the domain, so each sample SOLVES the
--     segment for the t whose x matches the phase and returns y. `"xy"`
--     is BezierXY: the path's own parameter is the motion, so t IS the
--     local phase u and both x(t) and y(t) are evaluated directly --
--     no solve, no monotonicity requirement, and the segment's duration
--     column (arc length, as the exporter packs it) is the only thing
--     placing phase on the curve. The result then carries `x` beside
--     `y` and reports `mode = "bezierxy"`; every other mode leaves `x`
--     nil, so reading a coordinate off an envelope fails loudly instead
--     of returning something stale. The key is spelled
--     `path_mode`, not `mode`, because `mode` is already the result
--     table's representation word ("bezier"/"xy"/"none").
--   * DIRECTION FILTER VS. LOOPING, inherited from the UGen and documented
--     rather than fixed: a wrap is one large REVERSE crossing, so
--     `stepQueue = 1` ignores it (correct), while `stepQueue = 2` emits the
--     whole table backwards on every wrap. Use 2 for scrubbing, 1 for a
--     forward sequence that loops.

--- Options for Lookup:new / Lookup:set. Every key is optional; see `Lookup:set`.
---@class LookupOpts
---@field x? number[]  breakpoint positions, 1-based (#x may differ from #y -- the shorter wins)
---@field y? number[]  breakpoint values
---@field c? number|number[]  curve, per SEGMENT; a one-element array broadcasts
---@field bezier? number[]  flat 9-per-segment array; wins over x/y when present
---@field path_mode? "env"|"xy"  "env" solves y from x (BezierEnv), "xy" evaluates x(t), y(t) (BezierXY); default "env"
---@field interp? number  0 = stepped, non-zero = interpolating; default 1
---@field loop? boolean|number  falsy/0 = clamp-and-hold, truthy/non-zero = wrap; default 0
---@field stepQueue? -1|0|1|2  0 off, 1 forward, -1 reverse, 2 both (stepped mode only); default 0
---@field queueMode? "stream"|"burst"  default "stream"
---@field maxSegments? integer  ring capacity and Bezier segment clamp; default 256

---@class Lookup : LookupOpts
---@field x number[]  breakpoints; nil when built from `bezier`
---@field y number[]
---@field c number|number[]
---@field bezier number[]  nil when built from x/y
---@field path_mode "env"|"xy"  filled in by _validate, like the rest below
---@field interp number
---@field loop boolean|number
---@field stepQueue -1|0|1|2
---@field queueMode "stream"|"burst"
---@field maxSegments integer
---@field _warned table<string, boolean>
---@field _xyIdx integer?
---@field _bezierSeg integer?
---@field _bezierFirst boolean
---@field _bezierLastT number
---@field _cum number[]  Bezier prefix sum; nil unless built from `bezier`
---@field _numSegments integer
---@field _result table
---@field _crossed table
---@field _q integer[]
---@field _qHead integer
---@field _qCount integer
---@field _qPrimed boolean
---@field _qPrevIdx integer?
local Lookup = {}
Lookup.__index = Lookup

-- ===========================================================================
-- Small numeric helpers
-- ===========================================================================

--- Clamp v into [lo, hi].
---@param v number
---@param lo number
---@param hi number
---@return number
local function clip(v, lo, hi)
    if v < lo then return lo end
    if v > hi then return hi end
    return v
end

--- True if `v` means "on" for a loop/gate-style option: not nil, not
--- false, not the number 0.
---@param v any
---@return boolean
local function isOn(v)
    return v ~= nil and v ~= false and v ~= 0
end

-- ===========================================================================
-- Construction
-- ===========================================================================

--- lk = Lookup:new{ x=, y=, c=, bezier=, interp=1, loop=0, maxSegments=256 }
--- See the module header for what each option means; `Lookup:set` documents
--- the full option list and defaults.
---@param opts? LookupOpts  options; see `Lookup:set` for the full list and defaults
---@return Lookup
function Lookup:new(opts)
    local self = setmetatable({}, Lookup)
    self._warned = {}
    self._xyIdx = nil
    self._bezierSeg = nil
    self._bezierFirst = true
    self._bezierLastT = 0
    self._segEdges = nil
    self._numSegments = 0
    self._result = { y = 0, x = nil, relPhase = 0, stepIndex = 0, delta = 0, mode = "none", crossed = nil }
    self._crossed = {} -- reused burst-mode scratch, like _result
    self:_qClear()
    self:set(opts or {})
    return self
end

--- Merge `opts` into this Lookup in place (mirrors `Sequence:set`), then
--- re-validate and rebuild the Bezier segment-edge table. Does NOT re-arm warnings
--- that already fired -- use `:reload()` for that.
---
--- Options: `x`, `y` (breakpoint arrays, 1-based, #x may differ from #y --
--- the shorter wins), `c` (curve, a number or an array indexed BY SEGMENT,
--- broadcast to every segment if it has one element), `bezier` (flat
--- 9-per-segment array, wins over x/y when present), `path_mode` ("env" =
--- solve y from x, BezierEnv; "xy" = evaluate x(t), y(t) at t = u, BezierXY;
--- default "env" -- see the module header), `interp` (0 = stepped,
--- non-zero = interpolating; default 1), `loop` (falsy/0 = clamp-and-hold,
--- truthy/non-zero = wrap; default 0), `stepQueue` (0 off, 1 forward,
--- -1 reverse, 2 both; default 0 -- stepped mode only), `queueMode`
--- ("stream" = UGen-faithful, one crossing per call; "burst" = report the
--- landing segment live and list the skipped ones in `crossed`; default
--- "stream"), `maxSegments` (ring capacity and the Bezier segment clamp;
--- default 256).
---@param opts LookupOpts  option fields copied onto the object, which is then validated and its tables rebuilt
---@return Lookup self
function Lookup:set(opts)
    for k, v in pairs(opts or {}) do
        self[k] = v
    end
    self:_validate()
    self:_buildCum()
    return self
end

--- Mirrors the UGen's `t_reload`: re-validate, rebuild the Bezier segment-edge
--- table, and re-arm every warning so a condition that already printed
--- once can print again.
---@return Lookup self
function Lookup:reload()
    self._warned = {}
    self._xyIdx = nil
    self._bezierSeg = nil
    self._bezierFirst = true
    self._bezierLastT = 0
    self:_qClear()
    self:_validate()
    self:_buildCum()
    return self
end

--- Structural validation -- assert, never error(), matching Sequence.lua's
--- convention. Anything the UGen can only discover mid-stream (non-monotonic
--- x, a zero duration sum, a clamped segment count) is handled separately,
--- via `:_warn`, not here.
function Lookup:_validate()
    if self.x ~= nil then
        assert(type(self.x) == "table", "Lookup:set: x must be a table, got " .. type(self.x))
    end
    if self.y ~= nil then
        assert(type(self.y) == "table", "Lookup:set: y must be a table, got " .. type(self.y))
    end
    if self.c ~= nil then
        assert(type(self.c) == "table" or type(self.c) == "number",
            "Lookup:set: c must be a table or a number, got " .. type(self.c))
    end
    if self.bezier ~= nil then
        assert(type(self.bezier) == "table",
            "Lookup:set: bezier must be a table, got " .. type(self.bezier))
        assert(#self.bezier % 9 == 0,
            "Lookup:set: bezier length must be a multiple of 9, got " .. #self.bezier)
    end
    if self.path_mode == nil then self.path_mode = "env" end
    assert(self.path_mode == "env" or self.path_mode == "xy",
        'Lookup:set: path_mode must be "env" or "xy", got ' .. tostring(self.path_mode))
    if self.interp == nil then self.interp = 1 end
    if self.loop == nil then self.loop = 0 end
    if self.stepQueue == nil then self.stepQueue = 0 end
    if self.queueMode == nil then self.queueMode = "stream" end
    assert(self.queueMode == "stream" or self.queueMode == "burst",
        'Lookup:set: queueMode must be "stream" or "burst", got ' .. tostring(self.queueMode))
    if self.maxSegments == nil then
        self.maxSegments = 256
    else
        assert(type(self.maxSegments) == "number" and self.maxSegments >= 1,
            "Lookup:set: maxSegments must be a number >= 1, got " .. tostring(self.maxSegments))
    end
end

--- Print `msg` once per warned window (re-armed by `:reload()`), mirroring
--- the UGen's `Print` calls for conditions found mid-stream rather than at
--- construction.
---
--- Keyed PER CONDITION, as the UGen is (`qWarnedAlloc` and `qWarnedFull` are
--- separate fields): with one shared flag the first warning to fire would
--- silence every other condition for the life of the object, so a ring
--- overflow could go unreported because a non-monotonic `x` spoke first.
---@param key string  warning condition; each key prints at most once
---@param msg string  printed the first time `key` fires
function Lookup:_warn(key, msg)
    if not self._warned[key] then
        print(msg)
        self._warned[key] = true
    end
end

-- ===========================================================================
-- Step queue (port of PhraseLookup.cpp:160-202 and the crossing block at
-- :395-423)
--
-- A fixed-capacity ring of SEGMENT INDICES, never of captured values: what
-- `y[k]` and `x[k+1] - x[k]` are is read at POP time, for the same reason
-- `at()` re-reads the tables every call -- an in-place edit between push and
-- pop should be seen, not held back by a stale copy.
-- ===========================================================================

--- Reset the ring and un-prime it, so that switching the queue back on does
--- not read a stale `_qPrevIdx` as one enormous crossing.
function Lookup:_qClear()
    self._q = self._q or {}
    self._qHead = 1
    self._qCount = 0
    self._qPrimed = false
    self._qPrevIdx = nil
end

--- Push segment index `k`. A full ring drops the OLDEST entry: the entries
--- nearest the playhead are the ones still worth hearing, the ones furthest
--- behind it are already late.
---@param k number  segment index (1-based, as `stepIndex`)
function Lookup:_qPush(k)
    local cap = math.floor(self.maxSegments or 256)
    if cap < 1 then return end
    if self._qCount >= cap then
        self._qHead = (self._qHead % cap) + 1
        self._qCount = self._qCount - 1
        self:_warn("queueFull", ("Lookup: step queue full at %d entries -- dropping the oldest. "
            .. "Raise maxSegments, or slow the phase down."):format(cap))
    end
    self._q[((self._qHead - 1 + self._qCount) % cap) + 1] = k
    self._qCount = self._qCount + 1
end

--- Pop the oldest queued index, or nil when the ring is empty.
---@return number|nil
function Lookup:_qPop()
    if self._qCount <= 0 then return nil end
    local cap = math.floor(self.maxSegments or 256)
    local k = self._q[self._qHead]
    self._qHead = (self._qHead % cap) + 1
    self._qCount = self._qCount - 1
    return k
end

--- Crossing detection, shared by both `queueMode`s and ported from the C++
--- block at PhraseLookup.cpp:395-423. Call once per `at()`, after segment
--- selection. Fills `self._crossed` with the indices stepped OVER since the
--- previous call (never the landing index `i`, which the caller reports
--- live in burst mode), and in "stream" mode pushes them onto the ring.
---
--- Stepped mode only: in the interpolating modes the intervening values are
--- already traversed call by call, so nothing went unheard.
---@param i number the segment just selected, 1-based
---@return number|nil popped # a queued index owning this call, "stream" only
function Lookup:_qStep(i)
    local crossed = self._crossed
    for n = #crossed, 1, -1 do crossed[n] = nil end

    local sq = tonumber(self.stepQueue) or 0
    local burst = (self.queueMode == "burst")

    if sq ~= 0 and self.interp == 0 then
        if self._qPrimed and i ~= self._qPrevIdx then
            local dir = (i > self._qPrevIdx) and 1 or -1
            -- 1 -> forward, -1 -> reverse, 2 -> both; read leniently so an
            -- out-of-range value is a direction choice, not an error.
            local admitted
            if dir > 0 then admitted = (sq >= 1) else admitted = (sq >= 2 or sq <= -1) end
            if admitted then
                for k = self._qPrevIdx + dir, i - dir, dir do
                    crossed[#crossed + 1] = k
                    if not burst then self:_qPush(k) end
                end
                -- ...and then the segment we actually LANDED on, but only if
                -- the ring is now non-empty -- because in that case the live
                -- result below does not run this call, and without this push
                -- index `i` would be reported by nobody: the next search
                -- compares against _qPrevIdx == i and sees no crossing at
                -- all. When nothing was queued (the ordinary one-segment
                -- advance, ring empty) the live result reports `i` with its
                -- REAL relPhase, which is strictly better than a queued
                -- entry's 0 -- so stepQueue changes nothing whatsoever until
                -- a step is genuinely skipped. Burst mode never needs this:
                -- it always reports `i` live.
                if not burst and self._qCount > 0 then self:_qPush(i) end
            end
        end
        self._qPrevIdx = i
        self._qPrimed = true
    elseif self._qCount ~= 0 or self._qPrimed then
        -- Turned off, or the mode changed under it. Drop what is pending
        -- rather than trickling it out.
        self:_qClear()
    end

    if burst then return nil end
    return self:_qPop()
end

--- Public crossing step, for callers that own their own segment search and
--- want only the admission rule. The old `Sequencer` Cursor used this: it walked
--- its own event index, then asked a bare burst-mode `Lookup` which indices
--- were stepped over, rather than restating the direction filter.
---
--- Returns the reused `crossed` array (empty on a one-segment advance).
---@param i number the segment index just selected, 1-based
---@return table crossed
function Lookup:crossings(i)
    self:_qStep(i)
    return self._crossed
end

-- ===========================================================================
-- Bezier: segment-edge table (cached; rebuilt only by new/set/reload)
-- ===========================================================================

--- Port of BS_RebuildTable (BezierCore.hpp:89-126): a normalized prefix sum
--- of each segment's duration (`bezier[(s-1)*9 + 1]`). A zero total falls
--- back to equal ratios; the last edge is forced to exactly 1 against fp
--- rounding; a segment count over `maxSegments` is clamped. Both fallback
--- paths warn once. No-op (clears the cache) when `bezier` isn't a table.
function Lookup:_buildCum()
    self._bezierSeg = nil

    if type(self.bezier) ~= "table" then
        self._segEdges = nil
        self._numSegments = 0
        return
    end

    local buf = self.bezier
    local numSeg = math.floor(#buf / 9)
    if numSeg > self.maxSegments then
        self:_warn("bezierClamp", ("Lookup:_buildCum: bezier has %d segments, maxSegments is %d -- clamping")
            :format(numSeg, self.maxSegments))
        numSeg = self.maxSegments
    end

    local sum = 0.0
    for s = 0, numSeg - 1 do
        sum = sum + buf[s * 9 + 1]
    end

    local segEdges = { [1] = 0.0 }
    if sum <= 0.0 then
        if numSeg > 0 then
            self:_warn("bezierZeroSum",
                "Lookup:_buildCum: segment durations sum to 0 -- using equal ratios")
        end
        for s = 0, numSeg - 1 do
            segEdges[s + 2] = (s + 1) / numSeg
        end
    else
        local acc = 0.0
        for s = 0, numSeg - 1 do
            acc = acc + buf[s * 9 + 1]
            segEdges[s + 2] = acc / sum
        end
        if numSeg > 0 then
            segEdges[numSeg + 1] = 1.0 -- guard fp rounding so the last edge is exactly 1
        end
    end

    self._segEdges = segEdges
    self._numSegments = numSeg
end

-- ===========================================================================
-- Bezier: segment select + Horner coefficients + Newton solve
-- ===========================================================================

--- Port of BezierSolveY (BezierCore.hpp): solve target-x -> t within the
--- active segment, then evaluate y at the solved t. A BRACKETED Newton
--- (Numerical Recipes' rtsafe) since 2026-09-13, moving together with the
--- C++: a Newton step that would leave the bracket, or that is not shrinking
--- it at least as fast as bisection would, is replaced by a bisection step.
--- f(0) = x0 - target and f(1) = x3 - target always have opposite signs, so
--- a root is guaranteed inside [0, 1] and every step either converges
--- quadratically or halves the interval. The four unbracketed iterations
--- this replaces returned a segment's END anchor wherever a handle was
--- pulled straight up (x'(0) = 0), and stalled for 18-40 samples across a
--- fold in x -- see svg-parse-to-data's PLAN.md, row 3 (closed by this).
---
--- On a segment whose x doubles back there can be several roots; the
--- bracket keeps whichever one the sign test leaves on its side, which is
--- deterministic and never stalls but is no promise of continuity across
--- the fold. Seeded from the previous call's t when still in the same
--- segment (else from u), as before. Lua is double where the UGen is
--- float32, so the two agree to \~1e-6, not bit-exactly.
local SOLVE_MAX_ITER = 24
local SOLVE_TOL_T = 1e-6
---@return number y
function Lookup:_bezierSolveY(ax, bx, cx, dx, ay, by, cy, dy, x3, u, seg, prevSeg)
    local targetX = dx + u * (x3 - dx)

    -- Bracket, oriented so f(lo) <= 0 <= f(hi); a descending segment
    -- simply gets lo = 1, hi = 0.
    local lo, hi
    if dx - targetX <= 0 then lo, hi = 0, 1 else lo, hi = 1, 0 end

    local sameSeg = (not self._bezierFirst) and (seg == prevSeg)
    local t = sameSeg and self._bezierLastT or u

    -- A target exactly on an anchor IS that anchor: x(t) is flat there
    -- when the handle is vertical (a double root), and the seam with the
    -- next segment -- whose first sample is y0 exactly -- must not carry
    -- the solver's residual. u == 0 and u == 1 are every segment boundary.
    -- Skipping the loop is the point: evaluating f there rounds to
    -- +-1e-16 rather than 0, and a bracket update on that sign would walk
    -- t back off the anchor to within tolerance instead of onto it.
    local pinned = false
    if targetX == x3 then t, pinned = 1, true elseif targetX == dx then t, pinned = 0, true end

    local f = pinned and 0 or (((ax * t + bx) * t + cx) * t + dx - targetX)
    local dxold = math.abs(hi - lo)
    local step = dxold
    for _ = 1, SOLVE_MAX_ITER do
        if f == 0 then break end
        if f < 0 then lo = t else hi = t end
        local sl = (3 * ax * t + 2 * bx) * t + cx
        -- Newton lands outside (lo, hi), or is not converging at least as
        -- fast as bisection: bisect instead. A zero slope makes both
        -- products f*f > 0, so it takes this branch and never divides.
        local outside = (((t - hi) * sl - f) * ((t - lo) * sl - f)) > 0
        local slow = math.abs(2 * f) > math.abs(dxold * sl)
        dxold = step
        if outside or slow then
            step = 0.5 * (hi - lo)
            t = lo + step
        else
            step = f / sl
            t = t - step
        end
        if math.abs(step) < SOLVE_TOL_T then break end
        f = ((ax * t + bx) * t + cx) * t + dx - targetX
    end

    t = clip(t, 0, 1)
    self._bezierLastT = t
    self._bezierFirst = false

    return ((ay * t + by) * t + cy) * t + dy
end

--- Port of BezierStep (BezierCore.hpp:209-266) plus the per-UGen last
--- step: BezierSolveY in "env" mode (BezierEnv_next), a direct Horner
--- evaluation of both polynomials at t = u in "xy" mode (BezierXY_next).
--- Returns val, relPhase (u), stepIndex (1-based segment), delta (a
--- duration RATIO -- see the module header), and x -- the evaluated x
--- coordinate in "xy" mode, nil in "env" mode.
---@param phaseVal number  playhead; wrapped into [0, 1) when `loop` is on, otherwise clamped to 0..1
---@return number val, number relPhase, number stepIndex, number delta, number|nil x
function Lookup:_bezierStep(phaseVal)
    local numSeg = self._numSegments or 0
    if numSeg == 0 or self._segEdges == nil then
        return 0, 0, 0, 0, nil
    end
    local segEdges = self._segEdges

    -- 1. Read phase, wrap/clamp.
    local phase
    if isOn(self.loop) then
        phase = phaseVal - math.floor(phaseVal) -- wrap into [0, 1)
    else
        phase = clip(phaseVal, 0, 1)
    end

    -- 2. Segment selection: cached index first, else binary search the
    -- prefix sum.
    local i = self._bezierSeg
    if i == nil or i < 1 or i > numSeg or phase < segEdges[i] or phase >= segEdges[i + 1] then
        local lo, hi = 1, numSeg + 1
        while lo < hi - 1 do
            local mid = math.floor((lo + hi) / 2)
            if segEdges[mid] <= phase then lo = mid else hi = mid end
        end
        i = lo
    end
    if i > numSeg then i = numSeg end
    if i < 1 then i = 1 end
    local prevSeg = self._bezierSeg
    self._bezierSeg = i

    -- 3. Local phase u, guarding a zero-width segment.
    local loC, hiC = segEdges[i], segEdges[i + 1]
    local width = hiC - loC
    local u = (width > 0) and clip((phase - loC) / width, 0, 1) or 0

    -- 4. Horner coefficients, computed fresh every call so an in-place
    -- edit of `bezier` is live.
    local buf = self.bezier
    local base = (i - 1) * 9
    local x0, y0 = buf[base + 2], buf[base + 3]
    local x1, y1 = buf[base + 4], buf[base + 5]
    local x2, y2 = buf[base + 6], buf[base + 7]
    local x3, y3 = buf[base + 8], buf[base + 9]

    local cx = 3 * (x1 - x0)
    local bx = 3 * (x0 - 2 * x1 + x2)
    local ax = -x0 + 3 * x1 - 3 * x2 + x3

    local cy = 3 * (y1 - y0)
    local by = 3 * (y0 - 2 * y1 + y2)
    local ay = -y0 + 3 * y1 - 3 * y2 + y3

    local delta = segEdges[i + 1] - segEdges[i]

    if self.path_mode == "xy" then
        -- BezierXY_next: t IS the driving clock. No solve, so the
        -- segment need not be x-monotone and the Newton state
        -- (_bezierLastT/_bezierFirst) is never consulted.
        local t = u
        local xv = ((ax * t + bx) * t + cx) * t + x0
        local yv = ((ay * t + by) * t + cy) * t + y0
        return yv, u, i, delta, xv
    end

    local val = self:_bezierSolveY(ax, bx, cx, x0, ay, by, cy, y0, x3, u, i, prevSeg)
    return val, u, i, delta, nil
end

-- ===========================================================================
-- XY: port of XYStep (PhraseLookup.cpp:299-464), every edge case
-- ===========================================================================

--- Port of XYStep. Returns val, relPhase (u), stepIndex (1-based segment,
--- 0 when there is no valid segment), delta for the current x/y/c/interp/
--- loop settings. `len = min(#x, #y)`.
---@param phaseVal number  playhead in `x` units; wrapped by floored modulo when `loop` is on
---@return number val, number relPhase, number stepIndex, number delta
function Lookup:_xyStep(phaseVal)
    local x, y = self.x, self.y
    local len = math.min(#x, #y)

    if len == 0 then
        self._xyIdx = nil
        return 0, 0, 0, 0
    end
    if len == 1 then
        self._xyIdx = nil
        return y[1], 0, 1, 0
    end

    local phase = phaseVal
    local maxPhase = x[len]
    local i, u
    local held = false
    local search = true

    if isOn(self.loop) then
        -- FLOORED modulo, which is what the UGen's fmod-then-add-if-negative
        -- pair computes (fmod first, THEN add maxPhase only if still
        -- negative -- not add-then-fmod; see PhraseLookup.cpp:330-346 for
        -- why that order glitches). Written as one floor expression rather
        -- than ported literally because `math.fmod` is NYI in LuaJIT: it
        -- stitches the trace (-jv shows `[TRACE 1 stitch math.fmod]`) and
        -- calls out to C every sample. Lua 5.1 DEFINES `a % b` as
        -- `a - floor(a/b)*b`, so this is that port, bit-identical, and the
        -- operator is slightly cheaper than spelling the floor out --
        -- 0.69 vs 0.99 ns on the bare op, ~17.5 vs ~19.2 ns on a whole
        -- loop-mode `at()`, against ~27-31 ns for the fmod original.
        -- Measured on LuaJIT 2.1, three harness variants. Beware smaller
        -- in-situ numbers here: `at()` sits near a trace-formation cliff
        -- and some source layouts fall into a ~1.8 ns regime that any
        -- perturbation (a -jv flag, one extra warmup call, raising
        -- -Omaxtrace) loses again. It is not a property of the operator.
        -- The floored forms both drift from a true fmod once `phase` gets
        -- large (~1e-11 at phase 1e6), which no caller feeding phase in
        -- x's own units gets near.
        -- maxPhase <= 0 is a degenerate table; skip the wrap.
        if maxPhase > 0 then
            phase = phase % maxPhase
        end
    else
        -- Clamp and hold, rather than retrigger, at either end.
        if phase <= x[1] then
            i, u, search = 1, 0, false
        elseif phase >= x[len] then
            i, u, held, search = len - 1, 1, true, false
        end
    end

    if search then
        -- Cached-index fast path, else binary search -- same shape as
        -- BezierStep's segment selection.
        i = self._xyIdx
        if i == nil or i < 1 or i > len - 1 or phase < x[i] or phase >= x[i + 1] then
            local lo, hi = 1, len
            while lo < hi - 1 do
                local mid = math.floor((lo + hi) / 2)
                if x[mid] <= phase then lo = mid else hi = mid end
            end
            i = lo
        end
        i = clip(i, 1, len - 1)
        u = -1 -- computed below, once delta is known
    end
    self._xyIdx = i

    local x0, x1 = x[i], x[i + 1]
    local y0, y1 = y[i], y[i + 1]
    local delta = x1 - x0 -- always x1 - x0, never a queue-path negation

    if delta < 0 then
        self:_warn("nonMonotonic", ("Lookup:_xyStep: x is not monotonically increasing at segment %d " ..
            "(x[%d]=%s > x[%d]=%s) -- searching anyway"):format(i, i, tostring(x0), i + 1, tostring(x1)))
    end

    if search then
        u = (delta > 0) and clip((phase - x0) / delta, 0, 1) or 0
    end

    -- ---- step queue ------------------------------------------------
    -- Between segment selection and the value computation: a popped queue
    -- entry, when there is one, OWNS this call's outputs.
    local popped = self:_qStep(i)
    if popped ~= nil then
        -- The table may have shrunk between push and pop, so clamp to the
        -- segment range that exists NOW.
        local qk = clip(popped, 1, len - 1)
        return y[qk], 0, qk, x[qk + 1] - x[qk]
    end

    local val
    if self.interp == 0 then
        -- stepped -- c is irrelevant regardless of whether it's set.
        val = held and y[len] or y0
    elseif self.c == nil then
        val = y0 + u * (y1 - y0) -- linear
    else
        local cv
        local c = self.c
        if type(c) == "number" then
            cv = c
        else
            local nc = #c
            if nc == 0 then
                cv = nil
            else
                cv = c[math.min(i, nc)]
            end
        end
        if cv == nil or cv == 0 then
            val = y0 + u * (y1 - y0) -- c == 0 would divide by exp(0)-1 == 0
        else
            local gp = (math.exp(cv * u) - 1) / (math.exp(cv) - 1)
            val = y0 + gp * (y1 - y0)
        end
    end

    return val, u, i, delta
end

-- ===========================================================================
-- Public API
-- ===========================================================================

--- Evaluate at `phase`, resolved fresh every call: Bezier first (wins over
--- everything, including `interp`), then XY, else a zeroed fallback.
---
--- Returns a table REUSED between calls (like `Sequence:at`'s result) --
--- `y` (the value -- named `val` until 2026-09-13, so a trajectory reads as
--- the `x`/`y` pair it is), `relPhase` (local phase within the active
--- segment, clamped 0..1),
--- `stepIndex` (**1-based**, see the module header), `delta` (active segment
--- width -- real units for XY, a duration ratio for Bezier), `mode`
--- (`"bezier"` | `"xy"` | `"none"`), and `crossed` -- in `queueMode =
--- "burst"` only, a REUSED array of the segment indices stepped over since
--- the previous call, in order and excluding the landing segment (which is
--- reported live as `stepIndex`); `nil` in "stream" mode and outside XY.
--- `x` is the evaluated x coordinate when a `bezier` table is read in
--- `path_mode = "xy"` (then `mode` is "bezierxy"); nil in every other mode.
---@param phase number  playhead; a `bezier` table reads it as 0..1 (wrapped when `loop` is on), an `x`/`y` table in `x` units
---@return table result
function Lookup:at(phase)
    local r = self._result

    -- First match wins, and each arm requires the table to VALIDATE, not
    -- merely to be present: a `bezier` that yields no segments (an empty
    -- table passes the multiple-of-9 assert) falls through to XY rather
    -- than claiming the mode and reporting zeros, and an x/y pair with no
    -- common length reads "none". Mode is the caller's signal for which
    -- units `delta` is in, so a mode nothing can be evaluated in is a lie.
    if (self._numSegments or 0) > 0 then
        -- Bezier takes over: drop anything pending rather than trickling it
        -- out against a table it no longer refers to.
        if self._qCount ~= 0 or self._qPrimed then self:_qClear() end
        local val, relPhase, stepIndex, delta, xv = self:_bezierStep(phase)
        r.y, r.relPhase, r.stepIndex, r.delta = val, relPhase, stepIndex, delta
        r.x = xv
        r.mode = (self.path_mode == "xy") and "bezierxy" or "bezier"
        r.crossed = nil
    elseif type(self.x) == "table" and type(self.y) == "table"
        and math.min(#self.x, #self.y) > 0 then
        local val, relPhase, stepIndex, delta = self:_xyStep(phase)
        r.y, r.relPhase, r.stepIndex, r.delta, r.mode = val, relPhase, stepIndex, delta, "xy"
        r.x = nil
        r.crossed = (self.queueMode == "burst") and self._crossed or nil
    else
        if self._qCount ~= 0 or self._qPrimed then self:_qClear() end
        r.y, r.relPhase, r.stepIndex, r.delta, r.mode = 0, 0, 0, 0, "none"
        r.x = nil
        r.crossed = nil
    end

    return r
end

-- ===========================================================================
-- Also exported
-- ===========================================================================

--- Factory: turn a curve number (Env-style, indexed by segment elsewhere)
--- into a plain `function(u)` shaping function usable anywhere easing.lua's
--- `f(t)` convention is accepted. `c == nil` or `c == 0` is the identity
--- (linear).
---@param c number|nil  Env-style curve value; nil or 0 gives the identity (linear)
---@return fun(u: number): number
function Lookup.curveEase(c)
    if c == nil or c == 0 then
        return function(u) return u end
    end
    local denom = math.exp(c) - 1
    return function(u)
        return (math.exp(c * u) - 1) / denom
    end
end

return Lookup
