# Cue console in lua_core, and the cue list in the GUI

Status: agreed 2026-12-13. Commit 1 built 2026-12-13 (as specified; the console is a
`std::unique_ptr` member because the runner it reads is made in `init()`). Commit 2 built 2026-12-13 (as specified; as built: the shared-folder
prefix test compares realpaths, because efsw reports realpaths and `rebasePath` can return `..` paths).
Two commits, in this order.

1. **The console**: `lua_cli`'s REPL becomes one class both apps run on a thread of its own.
2. **The cue list**: the inspector shows the cue names and a click enters one; `l` prints the same
   list in the console.

## Decisions (agreed in discussion)

- The console's commands are `lua_cli`'s, in both apps, plus `/address args` lines and `l`.
- **The console never quits the app.** Ctrl-C does, gracefully, in both. `q` is no longer a
  command: it is Lua like any other line (and the existing hint prints `(to press the key: .q)`).
  Reason: a stray `q` + Enter in a terminal must not end a show.
- **End of input (Ctrl-D) closes the console, not the app.** It prints
  `console closed; Ctrl-C quits` and the thread ends. (Ignoring it and reading on was proposed
  first; a terminal that has gone away, such as an exited rlwrap, also reads as end of input,
  every time, so reading on would spin.)
- **No new event source.** A line starting with `/` is an OSC message handled exactly as if it had
  arrived on the app's OSC port: `/gl/...` sets the engine, `/anim/...` goes to the app, anything
  else reaches the cue as `"osc"`. A cue handles one address whatever sends it; the cue contract
  does not grow; a Lua statement cannot start with `/`, so no line that works today changes
  meaning.
- **The GUI list shows**: the cue order's cues, numbered; then every cue in `lua-lib/cues`, by name;
  and the current cue when it is in neither (a project cue the order does not list, entered with
  `c`). Other unlisted project cues do not appear.
- **`l`** prints the same list in the console.
- Prompt and log lines interleave as in `lua_cli` today: no line editor of our own; `rlwrap` gives
  history and editing.

## Commit 1: the console

### `src/app/CueConsole.{hpp,cpp}` (namespace `cue_app`)

Moved from `servers/lua_cli/LuaCliProcess.cpp`: `handleCommand` and its helpers (`goToCue`,
`goToCueNamed`, `isCueNameCommand`, `pressKeys`, `looksLikeKeyPress`, `printHelp`), and the prompt.

```cpp
class CueConsole
{
public:
  // `receive` takes a "/address args" line's bundle, as the program's OSC receive path would
  // (LuaCoreProcess::receivedBundle / LuaCliProcess::receivedBundle).
  CueConsole(CueRunner &runner, std::function<void(MapOSC &)> receive);
  ~CueConsole(); // stop()

  // Reads lines from `fd` on a thread of its own and runs them. Prints one line,
  // "console: h for help", then the prompt.
  void start(int fd);
  // Wakes the thread and joins it. Idempotent; a no-op if start() never ran.
  void stop();
};

// "/address args": int32 for an integer token, float for a number, string otherwise ("..." keeps
// spaces). nullopt and `error` set for a malformed line (an unterminated quote, an integer out of
// int32 range).
std::optional<MapOSC> parseOscLine(const std::string &line, std::string *error);
```

- **Reading**: the thread waits in `select()` on `fd` and the read end of a pipe the console owns;
  it `read()`s into its own buffer and splits on `\n` (a trailing `\r` stripped). Not
  `std::getline`: `std::cin`'s buffer hides typed-ahead input from `select`, and with `SA_RESTART`
  (below) a blocked `getline` never wakes. Not `poll()`: macOS `man 2 poll`, BUGS: "does not
  support devices", and a terminal is one.
- `stop()` writes one byte to the pipe, joins, closes both pipe ends. A command already running
  finishes first (join waits for it).
- `select()` failing with `EINTR` loops; any other error, or `read()` returning 0, ends the thread
  (printing the line above for 0).
- **Number tokens**: an integer is `[+-]?[0-9]+` within int32; a float is a token starting with a
  digit, sign or `.` that `strtof` consumes whole; everything else is a string. Atom types are the
  ones MapOSC's `'i'`, `'f'`, `'s'` atoms hold (`src/io/MapOSC.cpp`). One line is one message; a
  line with no arguments is a message with none.
- Dispatch order in `handleCommand`: empty → nothing; `h`, `n`, `p`, `r`; `c <name>`; `.keys`;
  `/...` → `parseOscLine` → `receive`, or the error on stderr; all digits → cue number; else Lua.
- Help text: drop the `q` line; add `/address args  an OSC message, as if received: /gl/lumakey/tol 0.3`
  and `Ctrl-C  quit`.

### Thread safety of `receive` from the console thread

The console thread becomes a second caller of `receivedBundle`, beside the UDP thread. Checked:
`SuperColliderManager` locks `managerMutex`; `AppStatus` locks `m_mutex`; `GUI::addOSCLog` locks
`m_log_mutex`; `ParameterRegistry::apply` is already called from several threads (cue output from
every tick thread, `sendOSCBundle`'s "Called from multiple threads"); `oscToLua` takes the Lua
lock. Nothing new is shared unlocked.

### `lua_core`

- `LuaCoreProcess` owns a `cue_app::CueConsole` (receive = `receivedBundle`), started at the very
  end of `init()`, after `m_status->start()`, only if `isatty(STDIN_FILENO)`. Declared after
  `m_show_runner`, so on destruction it goes first.
- `stop()` stops the console **first**, before `cue_app::disconnect`: a console command must not
  spawn a voice after the app's voices are freed.

### `lua_cli`

- Same ownership, start and stop placement. `repl()` becomes `run()`: waits until
  `cue_app::shutdownRequested()` (a 100 ms sleep loop). Without a terminal, `lua_cli` runs with no
  console until Ctrl-C/SIGTERM.

### Signals

`RestartCalls` exists only so `lua_cli`'s blocked `getline` returns on Ctrl-C. With no `getline`,
both apps install with `SA_RESTART`: delete the enum and its parameter
(`src/app/ShutdownSignal.{hpp,cpp}`, both `main`s), and update the header comment.

### Tests (`servers/tests/test_main.cpp`, new `test_cue_console`)

- `parseOscLine`: `/a 3 -2 0.5 .5 1e3 word "two words"` gives int, int, float, float, float,
  string, string; `/a` gives a message with no atoms; `/a "open` and `/a 99999999999` give nullopt
  and an error.
- A console on a pipe (test writes, console reads): a `/x 1` line reaches `receive` once with one
  int; a Lua line `console_probe = 7` sets the global (check with `globalIsNil`); closing the write
  end ends the thread; `stop()` on a console blocked with nothing written returns promptly
  (bounded wait, e.g. joined within 1 s).

### Docs

`CHANGELOG.md` (entry: console in lua_core, `/` lines, `q`/Ctrl-D, `RestartCalls` gone),
`docs/lua-cli.md` (commands table, quitting, that `lua_core` has the same console;
`rlwrap ./launch_animism.sh sc-dev`), `ARCHITECTURE.md` (the lua_cli paragraph at line ~45 names
`RestartCalls::No` and `getline`; lua_core's thread list gains the console thread), `CLAUDE.md`
(the `lua_cli` bullet: the REPL is now in `lua_core` too).

## Commit 2: the cue list

### `src/lua/CueList.hpp` (small header, so `GUI` need not include `CueRunner.hpp`)

```cpp
struct CueList
{
  std::vector<std::string> order;  // the cue order's names as last read; index 0 = cue 1
  std::vector<std::string> shared; // lua-lib/cues cues, canonical names, sorted
  int number = 0;                  // the current cue's number; 0: not in the order, or none
  std::string name;                // the current cue's canonical name; "": none
};

// A row clicked in the GUI: `number` for an order row, else 0 and `name`.
struct CuePick
{
  int number = 0;
  std::string name;
};
```

Readers: `GUI` (rows, highlight) and the console's `l`; `CuePick`: `LuaCoreProcess::draw`. Every field is meaningful to a reader that
just arrived: it is a snapshot of now, not a change event.

### `CueRunner`

- `CueList cueList() const` returns a copy under `m_cueListMutex`, a mutex of its own: **never the
  Lua lock**, because a tick can hold that for milliseconds and the render thread must not wait.
- `order`, `number`, `name` are written in `reportCueLoaded` (already under the Lua lock, at the
  end of every load, which is when the order file is re-read): `order` from the same names
  `cueNames()` returns, `number` and `name` from the current cue. Also once at the end of
  `initializeCueSystem`, so the list is right before the first load (as `cueNames()` is).
- `shared` is a recursive scan of `m_sharedCueDirectory` for `*.lua`, each turned into the
  canonical name (`.lua` stripped, `/` → `.`). Scanned in the constructor, and by the file watcher
  on any `Add`, `Delete` or `Moved` under that folder, a directory included (a deleted subfolder
  reports only itself). "Under" is a prefix test of the event's `dir` against
  `m_sharedCueDirectory`, so it holds whichever watch reported it. Today `handleFileAction` returns
  on anything but `Modified`; that check moves after the rescan. Those actions rescan only; they do
  not reload the cue.
- Lock order: `reportCueLoaded` holds the Lua lock and then takes `m_cueListMutex`; the watcher,
  `cueList()` and the GUI take only `m_cueListMutex`, and nothing holding it takes the Lua lock.
- `~CueRunner` destroys `m_fileWatcher` (after its `removeWatch` calls) before anything else, so
  the watcher's thread cannot write the snapshot while its members are being destroyed.

### GUI

- A "Cue" menu (an ImGui combo) at the top of the inspector (before the "Parameters" separator).
  Closed, it shows the current cue (`<n>  <name>`, `0  <name>`, a shared name, or `(none)`). Open,
  it lists (changed 2026-12-13, after use, from a list always shown; see "Decided against"):
  - the current cue first, as `0  <name>`, only when it is in neither list;
  - the order: `<n>  <name>` per entry (an entry listed twice shows twice);
  - `SeparatorText("lua-lib/cues")`, then each shared name.
  - Highlighted, and scrolled to on opening: the order entry `number` when `number > 0`;
    otherwise the entry whose name is `name`.
- **Choosing any entry but the current one** records a pick: `{ number, name }` (number for an
  order entry, 0 otherwise). Choosing the current one does nothing (`r` restarts a cue; a stray
  click in a show must not).
- `GUI::setCueList(const CueList &)` per frame before `drawInspector`;
  `std::optional<CuePick> GUI::takeCuePick()` after `buildFrame`. `LuaCoreProcess::draw` sends the
  pick as `/cue <number>` or `/cue "<name>"` through `m_show_runner->oscToLua`, on the window
  thread as keyboard navigation already is, after the GUI frame is built.

### Console `l`

Prints the same three groups, one per line, the current one marked `*`.

### Tests

`cueList()` before any load lists the order file (as the existing `cueNames` check does); `shared`
lists a `lua-lib/cues`-style folder's files by canonical name, a subfolder file as `dir.name`;
after entering an unlisted cue, `number == 0` and `name` is it.

### Docs

`CHANGELOG.md`, `ARCHITECTURE.md` (§6 cue system: the list; the GUI section), `docs/lua-cli.md`
(`l`), `lua-lib/cues/README.md` (cues there appear in the GUI list).

## Decided against

- **A `"console"` event source.** The cue would need a second branch, or a text parser, for a
  command it already takes over OSC. Typed OSC (`/` lines) gives the same reach with no contract
  change.
- **Console `q` / Ctrl-D quitting the app.** Ctrl-C already shuts down gracefully; a typo must not
  end a show.
- **Every `.lua` in the project's cue folder in the GUI list.** In sc-dev that folder is the
  project root: 18 files, six generated or not cues (`gl_types`, `osc_types`, `synth_controls`,
  `synth_types`, `sc_send_map`, `set-cue-order`), and a helper module cannot be told from a cue
  without loading it.
- **A line editor of our own** (redrawing the prompt around log lines): every thread's output would
  have to pass through it. `rlwrap` covers history and editing.
- **Routing console OSC through the UDP thread** (sending to the app's own port): not needed once
  `receivedBundle`'s parts were checked safe from two threads.
- **The cue list always shown** (a collapsing header over a region scrolling past ~12 rows): built
  first, and took too much of the inspector. The menu is one line closed, and entering a cue
  takes two clicks, which also makes a stray one harmless.
- **The GUI calling `cueNames()` per frame**: it takes the Lua lock on the render thread.
