# OSC namespace: `/cv`, `/gl`, `/video`, `/anim`

Status: agreed in chat 2026-11-27/28; built 2026-11-28 (see As built). **Reversed 2026-12-11:** one
shared `/cv/` prefix; each processor now has its own (`/cv/<processor>/<setting>`, "C3 spec,
addresses" in `docs/compositing-framework-plan.md`). The two items marked "spec
choice" were raised in chat with no objection, not discussed.

## Why

Every engine parameter used to sit at the OSC root. CV processors own root names such as `/invert`,
`/erosion`, `/filter/...` and `/seg/...`, and G4 makes a shader operation's name an address prefix,
so `shader-lib/invert.fs` was refused as clashing with the CV `/invert`. Every future operation name
would have to dodge every CV name. Splitting the engine's parameters under a root per subsystem
(the way the Max version used `/cv` and `/gl`) ends that, and leaves the root to cues and controllers.

## The rule

Every engine parameter address starts with one of four roots, by what it controls:

| root | registered by | what it controls |
|---|---|---|
| `/cv/` | `cvglCV`, every CV processor, and `/cv/resize` from the main process | analysis |
| `/gl/` | `cvglScene` only | drawables, built-in shaders, `/gl/chain`, user operations |
| `/video/` | the main process | which source, flip, movie transport, the frame reaching GL |
| `/anim/` | the main process, and the status code for `/anim/query` | the app: blackout, GUI mirror, status |

Unchanged, and outside this rule: `/cue n` stays at the root (the status protocol documents it),
`/sc/...` is scsynth's, `/<destination>/...` is routed out (`docs/osc-routing-plan.md`), `/midi/*`
are the MIDI input events a cue receives, and the analysis data (`/centroid/x`, `/hull/area`, ...)
is not a parameter and is not touched.

**A shared `/cv/` prefix, not one per processor.** Several processors register the same name
(`/thresh` x5, `/analysis/color_mode` x5, `/invert`, `/gauss/sigma`, `/erosion`, `/dilation` x4), and
the registry calls every handler for an address, so a cue sets the active processor's value without
knowing which processor is active. That stays true under `/cv/`.

## Address changes

**CV: prefix only.** `/<x>` becomes `/cv/<x>` for every `cvglCV` and processor parameter, leaf
unchanged: `/thresh` → `/cv/thresh`, `/use/preprocess` → `/cv/use/preprocess`, `/track/reset` →
`/cv/track/reset`, `/model/path` → `/cv/model/path`.

- Except `/analysis/color_mode` → `/cv/color_mode`: `/cv` replaces `analysis/`, as it does for
  `resize` below.

**Scene: prefix only.** `/<x>` becomes `/gl/<x>` for everything `cvglScene` registers: drawables
(`/gl/contour/enable`, `/gl/hull/to`), built-in shader parameters (`/gl/feedback/fade`), the name
parameters (`/gl/feedback/pregain/mask`, `/gl/mix/a`), `/gl/chain`, and operations
(`/gl/<op>/<input>`).

**Main process:**

| now | becomes |
|---|---|
| `/use/camera` | `/video/source` |
| `/camera/flip` | `/video/flip` |
| `/video/movie/frame`, `/video/movie/loop`, `/video/movie/hold` | unchanged |
| `/video/enable` | unchanged (gates the camera frame into the GL `camera` texture; CV keeps running) |
| `/video/black` | `/anim/black` (skips the scene render: the app's blackout) |
| `/video/mirror_gui` | `/anim/mirror_gui` |
| `/analysis/resize` | `/cv/resize`; the commented-out `/resize_scale` alias is deleted |

**Status protocol (outgoing):** `/anim/camera/<id>` → `/anim/video/<id>`, arguments unchanged.

**Stale cue addresses:** the five `/threshold` lines in `proj/basic-test` never matched a parameter
(the real one is `/thresh`); they become `/cv/thresh`.

## Behaviour changes

1. **Incoming `/anim/*`.** `cue_app::handleAnimMessages` (`AppStatus.cpp`) removes only
   `/anim/query` (and answers it). Every other `/anim/*` stays in the bundle and goes on to
   `setMainParams` and beyond exactly as any other parameter address does. Today it removes all of
   `/anim/*`, which would swallow `/anim/black`. `lua_cli` shares the handler and has no registry, so
   there an `/anim/black` reaches the cue as an ordinary message.
2. **Reserved destination names.** `ConfigLoader` already refuses an `osc.destinations` name `sc`
   (`ConfigLoader.cpp:47`); the same check refuses `cv`, `gl`, `video` and `anim`, naming the
   root's owner in the message. A cue's output `/<dest>/x` is routed out, so a destination with a
   root's name would take every message meant for that root.
3. **Operation names (a G4 spec change, J in `docs/compositing-framework-plan.md`).** An operation's
   name is refused only if it equals a segment the scene already owns directly under `/gl/` (the
   built-ins: `feedback`, `mix`, `chain`, `contour`, `hull`, ...). Destination names, `sc`, `anim`
   and every other subsystem's names no longer matter. Deleted: `kExternalOscNames` and the `taken`
   collection in `initMainParamHandlers` (`cvgl_lua_MainProcess.cpp` ~343-380), and
   `loadOperations`'s argument. Its `owned` set must be built from the segment **after** `/gl/`;
   `firstSegment` would now return `gl` for every built-in. `shader-lib/invert.fs` then loads as
   `/gl/invert/...` beside the CV `/cv/invert`.
4. **Where the root is written.** A literal address is written in full (`"/cv/thresh"`,
   `"/video/source"`), so grepping an address finds its definition. Where the scene composes an
   address (`"/" + prefix + "/enable"`, `"/" + op.name + "/" + in.name`), it takes `/gl` from one
   constant in `cvglScene`, and so does every message that quotes an address (the `/<prefix>/to`
   warnings, the `/chain` help), so what is printed is what you type. (A spec choice, not discussed
   in chat.)
5. **The GUI** special-cases `/use/camera` (`cvglGUI.cpp:332`); it becomes `/video/source`.

## Call sites

- Cue code in `proj/` and `lua-lib/`. The old address list is every address in the newest
  `proj/sc-dev/logs/cvgl-settings-*.txt` (a dump of the registry) plus the main-process table
  above. Also check for addresses built by concatenation (`"/" .. name`). `proj/*/logs/` are
  generated and `proj/plastisphere/original-odot-cues.json` is an archive: neither is edited.
- `servers/tests/test_main.cpp`, `servers/tests/fixtures/cue_1.lua`, `servers/tests/lua/`.
- The inspector console in the SuperCollider repo: `tools/synth-inspector/console/inspector_console/osc.py:211-213`,
  `tests/test_osc.py:166,177`, and the `cameras` heading in `render.py:661` becomes `video`.
- Docs: `ARCHITECTURE.md` (its examples and §2 summaries), `docs/osc-routing-plan.md` (the reserved
  names), `docs/app-status-protocol.md` (the `/anim` strip and `/anim/video/<id>`), `CLAUDE.md` where
  it quotes an address, `CHANGELOG.md`. Older plan docs (`mainprocess-param-audit.md`,
  `settings-dump-plan.md`, ...) are records of what was agreed then and are not rewritten.

## Verification

- `cvgl_tests` green with the moved addresses, plus:
  - every address `cvglScene` and `cvglCV` (with its processors) register starts with `/gl/` or
    `/cv/` respectively;
  - an operation named `invert` loads as `/gl/invert/...` while CV registers `/cv/invert`, and one
    named `feedback` is still refused;
  - `handleAnimMessages` removes `/anim/query` and leaves `/anim/black` in the bundle;
  - `ConfigLoader` refuses each of `sc`, `cv`, `gl`, `video`, `anim` as a destination name.
- The inspector console's own tests (`tests/test_osc.py`).
- Manual: in a running app, `/anim/black 1` blacks the scene and `/video/flip 1` flips the source.

## Decided against

- **Per-processor prefixes** (`/cv/canny/thresh`): shared names would stop reaching whichever
  processor is active.
- **Renaming `invert.fs`** (or any operation) to dodge a CV name: it treats the one clash and leaves
  every future operation name checked against CV's.
- **Loosening the operation check to exact-address clashes only**: `/invert` (CV) and
  `/invert/amount` (an operation input) would both exist, one inside the other.
- **`/vid`**: `/video` reads better and is already the prefix of the movie controls and
  `/video/enable`, so fewer addresses move.
- **`/cam`** as the source root: a movie file is a source too. **`/source`**: too vague as a root.
- **`/gl/black`**: keeps `/gl/` registered by the scene alone, so the operation-name check reads one
  owner.
- **Moving `/cue` under `/anim`**: it stays at the root.
- **Keeping `/resize_scale`** as an alias: pre-release, no compatibility.
- **Renaming the config key `cameras[]`** to match `/video`: a config API change, not proposed.
- **Reserving `midi` now**: nothing handles an outgoing `/midi/...` yet (see Later).
- **Adding the prefix inside `ParameterRegistry::add`** (spec choice, not discussed): the address
  would appear nowhere in the source, and the scene's messages would quote addresses without their
  root.

## As built (2026-11-28)

- No departure from the spec.
- `/flow/` was shared: `/flow/preset` is the DenseFlow processor's (now `/cv/flow/preset`), and the
  rest of `/flow/*` is the scene's flow pass (now `/gl/flow/*`).
- The operation-name test refuses `contour`, not `feedback`: `feedback` is also a reserved `/chain`
  word, so it is refused even if the check after `/gl/` is broken. Measured: with that check
  reading the first segment (`gl` for every address), only that assertion fails.
- `servers/tests/fixtures/shaders_names/takenname.fs` is deleted: it tested the refusal of a
  destination name as an operation name, which is gone.
- `m_osc_destination_names` is deleted with `kExternalOscNames`; the `taken` collection was its
  only reader.
- `/threshold` in `servers/tests/fixtures/cue_1.lua` is left as it is: a fixture, never a parameter.
- `ProcessorBasic`'s `/gauss_sigma`, an alias of `/gauss/sigma`, is deleted rather than moved.

## Later

- **MIDI output** as `/midi/...` in a cue's output bundle, handled the way `/sc/...` is; `midi`
  joins the reserved destination names then. Its message format (which port, note or CC) is its own
  design and should not copy the input's, which spreads one event over several messages
  (`/midi/type`, `/midi/channel`, `/midi/value`).
