# Cues by name (plan)

Status: built 2026-12-13, not yet tried in the app.

Load any cue file by name, whether the cue order lists it or not: `c <name>` in lua_cli, `/cue
"<name>"` over OSC, `lua.default_cue` as a name. A name is found in the project's cue folder, then
in the repo's `lua-lib/cues/`, which holds cues any project can use (a speaker test, a camera
check). The point is dev work: a file you want to run without adding it to a show's list.

## Agreed (chat, 2026-12-13)

1. **They are all cues.** Same contract (`init`/`update`/`close`), same lifecycle. Whether a cue is
   listed belongs to the set-cue-order, not to the file. `lua-lib/cues/` means "cues any project
   can use"; inside a project an unlisted cue can live in any subfolder (`c dev/foo`).
2. **A cue not in the order has number 0.** Next/previous from it (keyboard, MIDI `+1`, lua_cli
   `n`/`p`) go to cue 1, which the existing arithmetic already does; MIDI `-1` does nothing, as
   below 1 today.
3. **The current cue is known by its name.** Every reload (a save, the SC boot re-entry, `r`) loads
   that name again, then looks its number up in the order as just re-read. Editing the order
   while on a cue no longer jumps you to whichever file now sits at your number.
4. **`/cue` takes a string**: the one path for a name. lua_cli's `c` and `default_cue` both already
   go through `/cue`. The inspector console does not need to send names.
5. **Cue names are found in two folders only**, the project's cue folder first, then
   `lua-lib/cues/`, for listed cues too. Before, a cue name went through the whole `package.path`,
   where the cue folder came last, so a cue named like a lua-lib module (`gl`, `easing`) loaded
   the module.
6. **`lua.default_cue` takes a number or a name**, so the app can open on a repo test cue.
7. **A lua_core REPL is the next step**, its own commit: lua_cli's command handler moves to
   `src/app/`, with `c` in it.

## Decided against

- **A separate word for unlisted cues** ("sketch", "script"). The engine would treat them exactly
  like cues, and a file would change category, or folder, the moment it was added to the list. A
  different name would be earned by different behavior (running beside the current cue instead of
  replacing it; run-once with no `update`); neither is wanted now.
- **Names from the inspector console.** Not needed; `/cue "<name>"` works from any sender anyway.
- **Number lookup by name on every reload with no regard to the number held.** With the same file
  listed twice, reloading cue 5 would jump to its first listing; the held number wins when the
  order still names this file there.

## Spec

### Names

- **Canonical form:** strip one trailing `.lua`, then `/` becomes `.` (require's convention, which
  set-cue-order entries already use). Names are stored, compared and shown in this form, so
  `dev/foo`, `dev/foo.lua` and `dev.foo` are one cue.
- **Allowed:** non-empty; not starting with `/` or `~`; no `..` anywhere in the name as typed.
  Anything else is refused with `cue names are relative to the cue folder or lua-lib/cues: <name>`.
- **Found** with `package.searchpath(canonical, CVGL_CUE_PATH)`, where the C++ sets the global
  `CVGL_CUE_PATH` = `<cue_directory>/?.lua;<lua-lib/cues>/?.lua` (the second part only when that
  folder exists), and **loaded** with `loadfile` + `pcall`, the chunk called with the name as `...`
  as `require` does. `loadfile` always reads the file afresh, so no `package.loaded` clearing.
- The cue folder stays on `package.path` as today (a cue can still `require` a sibling module);
  `lua-lib/cues/` does not go on it. The order file is still `require`d as today.

### Embedded CueManager (`CUE_MANAGER_SCRIPT` in `src/lua/CueRunner.cpp`)

`load_cue` and `name_at` are replaced; `load_order` and `names` stay.

- `canonical(name)` -> the canonical form.
- `index_of(cname)` -> the first index whose entry's canonical form is `cname`, else 0. Reads
  `self.cue_order`; the caller has re-read it.
- `path_of(cname)` -> the file's path, or `nil, err` (the refusal above, or searchpath's list of
  the files it tried).
- `lookup(name)` -> re-reads the order; returns `cname, index, found, err` (`found` false with
  `err` when `path_of` fails).
- `load(cname, number)` -> re-reads the order. `cname` nil or `""`: the cue at `number`, or
  `ERROR: No cue at index <n>` and `nil, "", number`. The number returned is `number` when the order
  still names `cname` there, else `index_of(cname)` (0 when unlisted). Loads the file; prints
  `Loading cue: <n> -> <name>`, or `Loading cue: <name> (not in the cue order)`; an error loading it
  prints `ERROR loading cue: ...` as now. Returns `module|nil, cname, number`.

### CueRunner

- **Constructor:** a new parameter `sharedCueDirectory`, right after `cueDirectory`, no default;
  every caller updated (`newCueRunner`; each test construction passes `""` except the new test).
  Used only when non-empty and a directory: put on `CVGL_CUE_PATH` (set beside
  `CVGL_CUE_ORDER_FILE`, before the CueManager script runs) and watched, recursively, by a second
  efsw watch on the same listener, its own `WatchID` member, removed in the destructor.
- **`m_currentCueName`** (`std::string`, guarded by `m_luaLock`): the canonical name of the cue
  entered or loaded; `""` after entering a number that has no cue.
  **`std::string currentCueName()`** (public, takes the lock).
- **`loadCue(bool callClose = true)`** takes no number: it calls `CueManager:load` with
  `m_currentCueName` (nil when empty) and `m_currentCueNumber`, and stores the name and number it
  returns. Everything else in it is unchanged. If the call to `load` itself raises, both stay.
- **Entering:** `enterCue(int n)` sets the name to `""` and the number to `n`; a new private
  `enterCueNamed(cname)` sets the name and number 0. Both then do what `enterCue` does today
  (`m_cueEntered`, clear `m_stateCache`, restart the cue clock, `loadCue()`): one shared private
  function, not two copies.
- **`oscToLua`, `/cue`:** an int behaves as today. A string (typetag `'s'`; check the argument
  vector is non-empty first, `typetag(0)` throws on an empty one) goes through
  `CueManager:lookup`:
  - listed (`index > 0`): exactly the int path with that index (nothing if it is the current
    number);
  - not found: the error in red on stderr, and **nothing changes**: the running cue keeps running.
    (A typo must not close it. A file that exists but fails to load behaves as today: the old cue
    closes, nothing runs, and saving the fixed file loads it, because the name is held.)
  - unlisted: nothing if the current number is 0 and the current name is this one; else
    `enterCueNamed`, logging `Setting new Lua cue: <name> (was <n or name>)`.
- **`reloadIfChanged` / `reenterIfSCBooted`:** skip only when no cue was ever entered (name `""`
  and number 0); otherwise `loadCue()` (with `false` in the re-entry, as now). Their log lines name
  the cue. `reloadCue` is `loadCue()` under the lock.
- **`reportCueLoaded`** passes the held name to the status callback. `cueNameAt` and the Lua
  `name_at` then have no callers and are deleted.
- Keyboard and MIDI cue actions: unchanged.

### Config and apps

- `AppConfig`: `std::string default_cue_name` beside `int default_cue`. `ConfigLoader`:
  `lua.default_cue` as a string fills the name, as a number the int (as now).
- `startDefaultCue`: a name sends `/cue "<name>"`; else a number above 0 sends `/cue <n>`, as now.
- `newCueRunner`: the shared folder is `ConfigLoader::rebasePath("lua-lib/cues", projectRoot)`,
  resolved like the config's other repo paths (project folder, then repo root, then `ANIMISM_ROOT`,
  then cwd).
- `ConfigLoader::rebasePath` loses its special case "a path containing `cues` is returned
  project-relative even when it does not exist" (agreed 2026-12-13): it would send `lua-lib/cues`
  to `<project>/lua-lib/cues`. The rule moves unchanged to where `cue_directory` is read, the one
  path it was for: a relative `cue_directory` containing `cues`, not found in the project folder,
  is still returned project-relative (with a project root), so every existing config resolves as
  before. (`servers/lua_core/config.json`'s package path `lua-lib/cues/?.lua` is the one other path
  it touched; it now resolves to the repo's folder, which is what that path names.)
- lua_cli: `c <name>` where the rest of the line is one token of `[A-Za-z0-9_./-]` sends
  `/cue "<name>"` through `oscToLua`, as `<int>` does. Any other line starting `c` stays Lua
  (`c = 5`, `c "x"`, a bare `c`). Help line: `c <name>  go to a cue by name, listed or not: c
  test-speakers, c dev/foo`. Prompt: `cue 3>` when the number is above 0, `cue <name>>` when it is
  0 with a name, `cue 0>` otherwise.
- lua_core's Cmd+P label: `cue 3 (sc-2)` when listed, `cue <name>` when not, from `currentCue()`
  and `currentCueName()` (no longer `cueNames()`).
- `lua-lib/cues/README.md`: what the folder is for, how a name is found, that it hot-reloads.

### Tests (`servers/tests/test_main.cpp`, new `test_cue_by_name`, temp dirs as the cue-start test)

A cue folder with `set-cue-order` `{ "a", "b" }`, `a.lua`, `b.lua`, `dev/sketch.lua`, `clash.lua`;
a shared folder with `shared.lua` and its own `a.lua`; a package-path folder with its own
`clash.lua`. Each cue's `init` writes a marker naming its file. Status via `setStatusCallback`,
starts via `setCueStartFn`. Checks:

1. `/cue "dev/sketch"`: number 0, name `dev.sketch`, loaded, its init ran.
2. The same cue again as `"dev/sketch.lua"`, then as `"dev.sketch"`: no new start.
3. `/cue "b"`: number 2.
4. `/cue "nope"`: nothing changes (still 2, `b`, no close, no start).
5. `/cue "../x"` and `/cue "/abs"`: refused, nothing changes.
6. `/cue "shared"`: loads from the shared folder, number 0.
7. `/cue 1` loads the project's `a`, not the shared one; `/cue "clash"` loads the cue folder's,
   not the package path's.
8. On `b` (2), rewrite the order to `{ "b", "a" }`, `reloadCue()`: number 1, name `b`.
9. On an unlisted cue, `reloadCue()`: same file, number 0.
10. Order `{ "a", "a" }`: enter 2, `reloadCue()`: still 2.
11. `/cue 99` (no cue): status `(99, "", false)` as today.
12. The new constructor parameter: a test construction with a shared folder that does not exist
    behaves as with `""`.

### Docs

CHANGELOG (new entry); ARCHITECTURE §6 (the CueManager diagram, watched folders, name lookup) and
the config section (`default_cue`); CLAUDE.md (the cue-system paragraph's sentence calling
`lua-lib/cues/` deprecated, and lua_cli's command list); `docs/lua-cli.md` (command table, prompt);
`docs/app-status-protocol.md` (`/cue` takes a name; `/anim/cue/current` number 0 = a cue not in the
order; the `load_cue` mention).

## As built

- A name starting with `.` is refused too: `/abs` is `.abs` in canonical form, which searchpath
  would turn back into `/abs`.
- `/cue "<name>"` checks the file exists before the listed case: a listed name whose file is
  missing changes nothing, like any unknown name. `/cue <n>` for the same cue still closes the
  running cue, as before.
- The old `loadCue` left the CueManager table on the Lua stack after every load (`getField` keeps
  the table); the new one pops it.

## Open

- Not changed, noticed: `servers/lua_core/config.json` (the built-in default config) still names
  `lua-lib/cues/` as its cue folder and `lua-lib/engine` paths; `proj/midi-test` and
  `proj/stress-test` configs point at `src/lua/lua-lib/`, which no longer exists.
