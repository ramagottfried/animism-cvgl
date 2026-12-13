# lua_cli

Runs a project's cues against SuperCollider with no window and no camera. MIDI input, OSC in
and out, the timer tick and cue hot-reload work as in `lua_core`; the terminal is a prompt for
cue navigation, key presses and Lua.

Design and rationale: `lua-cli-plan.md`.

## Starting it

```bash
cmake --build build --target lua_cli -j
CVGL_BIN=lua_cli rlwrap ./launch_animism.sh sc-dev
```

`launch_animism.sh` finds the project's config exactly as it does for `lua_core`; `CVGL_BIN`
only picks the binary. Or run it directly: `./build/lua_cli proj/sc-dev/config.json`.

`rlwrap` is optional (`brew install rlwrap`). Without it the prompt still works but has no
history, and the arrow keys print escape codes instead of moving the cursor.

Boot the SuperCollider server first, or after; either order works, as with `lua_core`.
Don't run `lua_cli` and `lua_core` on the same project at once: they would both try to listen
on the config's `receive_port`, and the second one cannot.

## Commands

The prompt shows the current cue: `cue 2>`, or `cue <name>>` for a cue the order does not list.

| Type           | Does                                                                 |
|----------------|----------------------------------------------------------------------|
| `3`            | go to cue 3 (the number from `set-cue-order.lua`)                    |
| `c <name>`     | go to a cue by name, listed or not: `c test-speakers`, `c dev/foo`   |
| `n` / `p`      | next / previous cue (from an unlisted cue, `n` goes to cue 1)        |
| `r`            | reload the current cue from disk                                     |
| `l`            | list the cues: the order, then `lua-lib/cues`; `*` marks the current one |
| `.a`           | press and release `a`, delivered to the cue as a `"key"` event       |
| `/gl/lumakey/tol 0.3` | an OSC message, handled as if it had arrived on the OSC port: `/anim/...` goes to the app, anything else reaches the cue as `"osc"` (in `lua_core`, `/gl/...` and `/cv/...` set the engine first). Numbers are int or float, `"..."` keeps spaces |
| `h`            | print the command list                                               |
| Ctrl-D         | close the console (the app keeps running)                            |
| Ctrl-C         | quit                                                                 |
| anything else  | run as Lua                                                           |

`q` is not a command: it is Lua like any other line, so a stray `q` + Enter cannot end a show.
The console reads stdin only when it is a terminal; without one `lua_cli` runs until Ctrl-C/SIGTERM.

`lua_core` has the same console when started from a terminal: `rlwrap ./launch_animism.sh sc-dev`.

Saving a cue file reloads it anyway, as in `lua_core`; `r` is for when you want to restart it
without an edit.

On quit the app frees its voice group, so persistent voices stop. The boot script's own nodes
are left alone.

## Pressing keys

A cue's key bindings (`source == "key"` in `update`) normally come from the window. Here, start a
line with `.`:

```
cue 1> .a            -- what pressing a in the window does
cue 1> .g a          -- several keys, one after another
cue 1> .A            -- a with shift held
cue 1> .space        -- named keys
```

Each key arrives as a press (`/key/state 1`) then a release (`/key/state 0`), as the window
sends them. The names are those `keyboard_map.lua` uses: `a`–`z`, `0`–`9`, `space`, `enter`,
`escape`, `tab`, `backspace`, `left`, `right`, `up`, `down`, `=`, `-`, `[`, `]`.
A plain number is a cue change; `.1` presses the 1 key. A key name typed without the `.`
(`g`) is Lua, an unset global; the CLI prints `(to press the key: .g)` after the `nil`.

`lua_cli` does not load `keyboard_map.lua`, so unlike in the window no key is held back for cue
navigation: every key reaches the cue.

## Lua at the prompt

Any line that is not a command runs in the same Lua state as the cue, between ticks.
An expression prints its value; a statement just runs:

```
cue 1> 1 + 2
3
cue 1> x = 5
cue 1> x * 2
10
cue 1> sc_lib = require("lib.sc")
cue 1> sc_lib.spawn(output, { def = "sineSlider", args = { amp = 0.1 } })
4000
```

- `output` is a fresh bundle for that line; whatever the line writes to it is sent when the
  line finishes, so `sc_lib` calls work as they do in a cue. `state` is the cue's state cache.
  Both exist only while the line runs.
- Globals persist between lines. A cue's `local`s cannot be reached; to poke at a cue from the
  prompt, have it keep what you need in a global, or bind a key to it and use `.key`.
- An error prints and the prompt carries on.
- Each line is one chunk, so a function or loop must fit on one line.

## Startup messages worth knowing

- `MidiManager: Device not found: <name>` — the config names a MIDI device that is not
  connected. Everything else still runs; check names with `./build/midi_probe`.
- Cue output to `/gl/`, `/cv/` and `/video/` is dropped without a message: there is no scene,
  CV or video here. Any other address with no destination still gets the yellow `[osc] ... has no
  destination` line, once per address.
- `clock_rate is 0` — the project has no timer, so a cue's `update` only runs on OSC, MIDI or
  key input.
