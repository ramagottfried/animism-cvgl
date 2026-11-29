# sc-patch.md — writing a chain as expressions (`sc_lib.patch`)

`lua-lib/lib/sc/patch.lua`. **Status (2026-11-13): prototype.** Unit-tested
(`servers/tests/lua/test_patch.lua`) and checked against the real planner; the syntax may still
change.

A patch is a second way to write the stage list that `sc_lib.chain` takes. It adds nothing to
the planner or to the server side: it produces the same stage tables `d.<def>(...)` does, with
`to` filled in for you.

```lua
local p = sc_lib.patch()

local t     = p.phraseDriver{ loop = 1, dur = 11 }
local car   = p.phrase(t, sc_lib.phrase(lib.mtof(30)))
local harm  = p.phrase(t, sc_lib.phrase{ y = { 1, 1.11 } })
local index = p.phrase(t, sc_lib.phrase{ y = { 1, 4, 1, 10 }, norm = true })

local modHz = car * harm
local mod   = p.fbSine{ freq = modHz }
local out   = p.fbSine{ freq = car + mod * (modHz * index), amp = 0.2 }
local pan   = p.panStereo(out, { pos = 0 })

sc_lib.chain(output, { key = "fm", stages = p:stages(pan, "mainPre") })
```

---

## 1. The idea

In the stage list form each stage says where its output **goes** (`to = "mod.freq"`). That reads
well for audio flow and badly for control maths, where the question is what a value is **made
of**.

In a patch, making a stage returns a **signal**: a Lua value that stands for that stage's output.
Using the signal somewhere makes the cable. You never write `to` for a connection inside the
patch, so you cannot send the same thing twice by accident or to the wrong inlet by a typo in a
string.

Two rules cover everything:

1. `p.<def>(...)` makes one stage and returns its output signal.
2. A signal used as an inlet, as a control value, or in arithmetic is connected to whatever
   uses it.

## 2. Making a stage

```lua
p.<def>([name], [signal, ...], [args])
```

| Part | What it is |
|---|---|
| `name` | Optional string, first. See §4. |
| signals | The stage's inlets in order: the first fills `in`, the second `in2`, then `in3`, ... |
| `args` | One table of the def's controls, as for `d.<def>`. A control given a **signal** is mapped from it; the others are sent as numbers. |

```lua
p.fbSine{ freq = 220 }               -- no inlets, plain number
p.fbSine{ freq = modHz }             -- freq mapped from the signal modHz
p.panStereo(out, { pos = 0 })        -- out -> in
p.mul(a, b)                          -- a -> in, b -> in2
p.phrase(t, sc_lib.phrase{ ... })    -- a phrase object is the phrase def's whole args
```

## 3. Arithmetic

| You write | What is built |
|---|---|
| `a * b` (two signals) | one `mul` stage |
| `a * 2`, `a / 2`, `a + 10`, `a - 10`, `-a`, `10 - a` | one `scaleOffset` stage |
| `a + b` (two signals) | **no stage**: whatever reads the sum gets a cable from each, and a destination hears the sum of its cables |
| `a - b` (two signals) | `b` through a `scaleOffset` of -1, then summed with `a` |
| `a / b` (two signals) | one `div` stage |
| `2 / a` | one `div` stage with `num = 2` and `a` on its second inlet |
| `a % b`, `a % 1`, `1 % a` | one `mod` stage; a number goes in its `den` (right) or `num` (left) control |
| `a ^ b`, `a ^ 2`, `2 ^ a` | one `pow` stage; a number goes in its `exp` (right) or `base` (left) control |

`div` gives 0 where the denominator is exactly 0, `mod` gives 0 for a divisor of 0, and `pow`
keeps the sign of a negative base (`-(|a| ^ b)`) and gives 0 for `0 ^ negative`, so nothing
downstream sees inf or NaN from these. `%` takes the sign of the divisor, as in Lua: `-0.25 % 1`
is 0.75.

Functions are stages, not operators:

| You write | What it is |
|---|---|
| `p.exp(a)`, `p.log(a)` | e to the `a`; the natural log (floored, never -inf) |
| `p.abs(a)` | absolute value |
| `p.min(a, b)`, `p.max(a, b)` | the smaller / larger of two signals; `p.max(a, { val = 0 })` against a number |
| `p.clip(a, { lo = 0, hi = 1 })` | `a` held inside lo..hi |
| `p.round(a, { step = 1 })` | `a` snapped to a multiple of `step`; `floor = 1` snaps down |
| `p.linexp(a, { lo = 20, hi = 20000 })` | a 0..1 signal mapped exponentially onto lo..hi |
| `p.change(a)` | a trigger whenever `a` changes value |
| `p.mtof(a)`, `p.ftom(a)`, `p.dbtoa(a)`, `p.atodb(a)` | unit conversions |

`p.slew(a, { up = t, down = t })` is the exponential smoother (a lag), despite its name.
`p.powCurve(a, { curve = x })` is the transfer function `a ^ exp(x)` in one stage: 0 leaves a
0..1 signal alone, positive `curve` rises late, negative rises early, and `curve` can be mapped.

Lua's precedence applies: `^` binds tighter than unary minus and `*`, and is right-associative,
so `-a ^ 2` is `-(a ^ 2)` and `a ^ b ^ c` is `a ^ (b ^ c)`.

So several signals into **one** inlet is `a + b`; one signal into **each** inlet is
`p.mul(a, b)`.

`p:sum(list)` is `list[1] + list[2] + ...` over a list of signals, for a list built by a loop
or `lib.mapFn`. Like `a + b` it builds no stage. (`lib.sum` would start from the number 0, and
`0 + a` builds a `scaleOffset`.)

```lua
local oscs = lib.mapFn(midi, function(m) return p.sawtooth{ freq = lib.mtof(m), amp = 0.2 } end)
local lp   = p.lowpass(p:sum(oscs), { freq = 800 })
```

Each operator that builds a stage builds one every time it runs. Store a result you use twice
(`local modHz = car * harm`) so that it is one stage read in two places.

## 4. Names

Every stage in a chain has a name. In a patch you rarely need to choose it, because the Lua
variable is what you wire with.

### Option 1: no name (the default)

```lua
local mod = p.fbSine{ freq = modHz }
```

The stage is named `<def><n>`, counting per def in the order the stages are made. The patch at
the top of this file produces:

```
phraseDriver1 phrase1 phrase2 phrase3 mul1 fbSine1 mul2 mul3 fbSine2 panStereo1
```

Generated names are not stable under editing: add another `fbSine` earlier in the patch and
`fbSine1` becomes `fbSine2`. That does not matter as long as nothing outside the patch refers to
the stage by name.

### Option 2: a name of your own

```lua
local mod = p.fbSine("mod", { freq = modHz })
```

Give a name when something refers to the stage by its string:

- **Setting it after spawn.** `sc_lib.chain` returns the stage node ids by name:

  ```lua
  local _, ids = sc_lib.chain(output, { key = "fm", stages = p:stages(pan, "mainPre") })
  sc_lib.set(output, ids.mod, { fb = 0.3 })
  ```

  (`sc_lib.set(output, "fm", {...})` by chain key reaches every stage at once and needs no stage
  names.)
- **A string target**, from `sig:to("mod.in2")` or from a `d.<def>` stage in the same chain
  (§6).
- **Readable printouts and error messages**: `harm` is easier to find than `phrase2`.

A name is a string without a `.` and is unique within the chain.

### Option 3: a prefix for the whole patch

```lua
local a = sc_lib.patch("a")      -- a_phrase1, a_mul1, ...
local b = sc_lib.patch("b")      -- b_phrase1, b_mul1, ...
```

The prefix goes in front of the **generated** names only. Use one per patch when two patches go
into the same chain; otherwise both would produce `mul1` and the chain refuses the duplicate.
Names you give yourself are used as written.

## 5. Leaving the patch

A signal reaches the outside world by a string target: a `~sends` bus, or a stage of the same
chain that was written in the stage list form.

```lua
p:stages(pan, "mainPre")         -- the usual last line: cable pan to mainPre, return the stages
pan:to("mainPre", "rev")         -- the same cabling at any point; returns the signal
p:stages()                       -- just the stage list
```

Two more ways to pick what leaves a stage:

```lua
t:out("done")      -- a named output of the stage (phraseDriver's doneOut)
sig:ch(0)          -- channel 0 only
```

## 6. Mixing with the stage list form

`d.<def>` stages stay, and both forms can share a chain. A patch signal reaches a `d` stage by
name:

```lua
stages = {
    p:stages(out, "lowpass"),
    d.svf("lowpass", { freq = 800 }, { to = "mainPre" }),
}
```

A reasonable split is `p` for control maths and `d` for a linear run of audio effects.

## 7. Mistakes

Misuse raises an error at the line that made it, rather than printing a warning and carrying on.

| Mistake | Message says |
|---|---|
| The same signal reaches the same destination twice | "reaches '...' twice"; for twice the level write `x * 2` |
| A `nil` where a signal was expected (a misspelt variable) | "argument N is nil (a signal that was never made?)" |
| Signals from two different `sc_lib.patch()` objects | "belong to different sc_lib.patch() objects" |
| A signal combined with a string, table, ... | "A signal combines with a number or another signal" |
| `p:stages(sig)` with no target | "say where the signal goes" |

## 8. In the editor

The SC boot writes the types for `p.<def>` into the project's `synth_types.lua`
(`SynthPatchDefs`, from `ServerFramework.writeSynthTypes`), next to the ones for `d.<def>`:

- `p.` completes the loaded def names; a name that is not a loaded def is flagged.
- A `{` in a `p.<def>(...)` call completes that def's controls, wherever the args table sits
  (`p.fbSine{`, `p.fbSine(car, {`, `p.fbSine("mod", car, {`).
- Hover shows the def's description, its inlets and output width, and the call with every
  control at its default: `p.fbSine([name], [in], { freq = 220, ... })`.
- Go-to-definition opens the def's body file.

The generated signature reads `fbSine(name?, in1?, args?)`, each parameter typed with everything
that can land at its position, because the name and the inlets are optional. `in1` is the inlet
`in` (`in` is a Lua keyword). A project whose `synth_types.lua` predates this shows
"undefined field" on every `p.<def>` until SC next rewrites the file.

## 9. Seeing what was built

`p:print()` prints the patch, one line per stage in the order they are spawned. Each line is
written the way a stage is made, `name = def(inlets){ args }`: a mapped control shows the signal
it is mapped from, a sum shows as `a + b`, and `-> target` is a cable that leaves the patch.
`tostring(p)` returns the same text. The FM example prints:

```
patch: 10 stages
  phraseDriver1 = phraseDriver{ dur = 11, loop = 1 }
  phrase1       = phrase(phraseDriver1){ val = phrase{...} }
  phrase2       = phrase(phraseDriver1){ val = phrase{...} }
  phrase3       = phrase(phraseDriver1){ val = phrase{...} }
  mul1          = mul(phrase1, phrase2)
  fbSine1       = fbSine{ freq = mul1 }
  mul2          = mul(mul1, phrase3)
  mul3          = mul(fbSine1, mul2)
  fbSine2       = fbSine{ amp = 0.2, freq = phrase1 + mul3 }
  panStereo1    = panStereo(fbSine2){ pos = 0 }  -> mainPre
```

It is where to look for the generated names (`mul2`, `fbSine1`) and for how many stages the
arithmetic made. An inlet with no cable while a later one has one shows as `_`
(`div(_, a){ num = 1 }` is `1 / a`). A named output is `drv1:done`, one channel is `osc1[0]`.
Stages written in the stage list form are not in the printout: a cable to one shows as a target.

## 10. Limits

- A feedback loop cannot be written: a signal exists only after its stage is made, so nothing
  can read a later stage. (The stage list form has the same rule.)
- Stages are spawned in the order they are made. That order is already writer-before-reader.
- `x * n + m` builds two `scaleOffset` stages, not one.
- Building a patch runs at spawn only (about 15 µs for the example above, measured standalone);
  nothing runs per tick.
