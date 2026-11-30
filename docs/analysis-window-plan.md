# Analysis window plan

Status: BUILT and tried live (2026-11-30).

## Goal

Move the data views (Plots, Raw OSC table, OSC log) out of the operator window into a separate OS
window, the **Analysis window**, so the operator window keeps the picture and the inspector, and
mapping work gets the room it needs. Also stop ImGui windows running off the bottom of the screen.

## Decided (in chat)

- The Analysis window is its **own GLFW window with its own ImGui + ImPlot context**. Not ImGui
  multi-viewport (see Decided against).
- It is **not a view**: it is not in `cvglViews`, never shows the picture, never paces. Its swap
  never waits (`glfwSwapInterval(0)`, as `cvglViews::open` sets on each view).
- Keys typed into the Analysis window reach cues as in the operator window; clicks and cursor
  there do not. Cmd+F/Cmd+W are ignored there. It presents after `swapAll`. Two-column table layout.
- Contents: Plots, Raw OSC table (with its Plot buttons), OSC log, and the **"CV Analysis"
  parameter section**. The CV section appears in BOTH windows; the inspector keeps every
  parameter section and loses only the data sections.
- Keys: **Cmd+I toggles the inspector** (was Cmd+A), **Cmd+A toggles the Analysis window**.
  A button in the inspector toggles it too. It also opens on its own on a Plot click in the Raw OSC
  table and when Lua's `plot()` uses a name never seen before (what opens the Plots window today).
- Placement: beside the operator window, worked out on the first show of each launch. No state
  file, no config key.
- Off-screen fix: every frame, each ImGui window's size is capped to its display and its position
  kept on it. Replaces `keepInspectorOnScreen`, which only moved, only on a display resize, and never
  at startup.

## Measured / read before writing this

- `imgui_impl_glfw.cpp` (1.93.1, docking) keeps a GLFWwindow -> ImGuiContext map and its callbacks
  look up the window's own context, so input reaches the right context with `install_callbacks =
  true`. Its header still says multi-context is "not well tested"; the shared-resource FIXME is the
  mouse cursor shape and gamepads, neither used here. **Verify by hand** (below).
- The backend chains to the callback that was set **before** it installed its own, and only for its
  own window. The operator window gets the app's callbacks first (`installInputCallbacks()` runs
  before `m_gui.init()`), so the Analysis window must get them before its ImGui init too.
- `output-plan.md` measured a view's non-waiting present at 0.3-0.6 ms mean, p95 under 4 ms, and
  that a *waiting* swap on a second window disturbs the pacing. Interval 0 avoids the latter.
- Cmd+A is the inspector today (`kAppShortcuts`); Cmd+I is unclaimed. Both are Cmd-gated, so bare
  `a`/`i` stay with the cues.
- The main ImGui context writes `imgui.ini` to the cwd (the inspector's position persists through
  it). Two contexts writing one file would fight.
- String parameters keep their edit state in `m_string_buffers` / `m_active_string_param_addr`.
  Drawn in two contexts, the context not editing clears the address every frame, which would undo
  the "don't overwrite while typing" guard in the one that is.

## Design

### Ownership

`cvglGUI` owns both contexts and the Analysis window's `GLFWwindow`. `cvglViews` is untouched.

```cpp
// cvglGUI
void init(GLFWwindow* operatorWindow, const std::function<void(GLFWwindow*)>& installAppCallbacks);
void shutdown();

// Data, once per frame, independent of which windows are shown (was the top of drawInspector).
void update(MapOSC& bundle, bool fresh);

// Operator context: beginFrame / drawInspector(bundle) / buildFrame / drawFrame, as today.
// Analysis context: built in draw() beside the inspector, presented after swapAll.
void buildAnalysis(MapOSC& bundle);   // CPU only; no-op while hidden
void presentAnalysis();               // GL render + swap in the Analysis window's GL context

bool m_show_analysis = false;

// Per window: the io of the context that window belongs to (ImGui::GetIO(ctx), so the current
// context does not matter); false for any other window, and after shutdown.
bool wantsKeyboard(GLFWwindow*) const;
bool wantsMouse(GLFWwindow*) const;
bool wantsTextInput(GLFWwindow*) const;
```

`m_show_plots` is deleted: the Plots window is now part of the Analysis window. Its two setters
(the Plot button, `takeNewGroup()`) set `m_show_analysis` instead.

### Creating the window (in `init`)

1. Operator context exactly as today; its `IniFilename` unchanged.
2. `glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE)`; create the window **sharing the operator window's
   GL context** (`glfwCreateWindow(w, h, "Analysis", nullptr, operatorWindow)`), then set the hint
   back to `GLFW_TRUE`. The other hints set by `cvglContext::setupWindow` (GL 4.1 core) are still in
   force, as they are for `cvglViews`' secondary windows. Default size 900x700, capped to the work
   area of the operator window's monitor.
3. Close button: a close callback that clears the should-close flag and sets `m_show_analysis =
   false` (as `refuseClose` does for views), so closing hides, never ends the app.
4. `installAppCallbacks(window)` — the app's key callback and user pointer, before step 5.
5. Make its GL context current; `glfwSwapInterval(0)`; create the second ImGui + ImPlot contexts,
   `io.IniFilename = nullptr`, same style as the operator context, no `DockingEnable` (nothing
   docks here); `ImGui_ImplGlfw_InitForOpenGL(window, true)`; `ImGui_ImplOpenGL3_Init`.
6. Restore the operator ImGui/ImPlot contexts as current and the operator GL context.

Every public `cvglGUI` call that touches ImGui sets the context it means (ImGui and ImPlot both)
and leaves the **operator** context current on return. Nothing outside `cvglGUI` sets an ImGui
context.

### Frame (main thread, `cvgl_lua_MainProcess`)

```
draw():   m_gui.update(bundle, fresh)
          m_gui.beginFrame(); m_gui.drawInspector(bundle); m_gui.buildFrame();   // operator
          m_gui.buildAnalysis(bundle);                                          // analysis, CPU
run():    poll; draw(); drawAll(...); waitForTick(); swapAll();
          m_gui.presentAnalysis();                                              // after the paced swap
```

- `buildAnalysis`: first syncs visibility (`glfwShowWindow` / `glfwHideWindow` when
  `m_show_analysis` differs from the window's state; on the first show of the launch, place it, see
  Placement). Hidden: returns, builds nothing. Shown: NewFrame / draw / Render in the analysis
  context. `ImGui_ImplOpenGL3_NewFrame` may create GL objects, so make the analysis GL context
  current around it and restore view 0's after.
- `presentAnalysis`: hidden or nothing built: return. Else make its GL context current, bind
  framebuffer 0, viewport to its framebuffer size, clear, `ImGui_ImplOpenGL3_RenderDrawData`,
  `glfwSwapBuffers`, then make view 0 current again (what `swapAll` leaves). After `swapAll` so it
  never delays the paced present.

### What the Analysis window draws

One ImGui window filling the OS window (no title bar, no move/resize, `NoBringToFrontOnFocus`),
holding a two-column table with `ImGuiTableFlags_Resizable` (not saved):

- Left (scrolling child): the "CV Analysis" section (same `drawParameterWidgets`, active processor
  line included), then Raw OSC Data, then OSC Log, as collapsing headers. CV Analysis open by
  default, the other two as today.
- Right: the Plots content — today's `drawPlotsWindow` body without its own `Begin`/`End`.

`drawParameterSections` takes a filter (all sections for the inspector, `"CV Analysis"` only here).
The Lua-indices checkbox stays in the inspector; both windows read the one flag.

### What the inspector loses / gains

Loses: Raw OSC Data, OSC Log, the "Show Plots window" checkbox. Gains: an "Analysis window
(Cmd+A)" toggle button where that checkbox was. Keeps: REC line, Configuration, every parameter
section, object labels, Lua-indices checkbox, frame-time line.

### Per-context edit state

The string-parameter edit state becomes one struct per context (`buffers`, `activeAddr`), chosen by
the context being drawn. Nothing else in `drawParameterWidgets` holds state between frames (check
while moving it; anything that does goes in the same struct).

### Input (`cvgl_lua_MainProcess`)

- `installInputCallbacks` splits into a per-window part, passed to `m_gui.init` for the Analysis
  window. That window gets **the key callback only**: no mouse button, no cursor position — a click
  or the cursor there has no place on the screen picture, and `mouseX()`/`mouseY()` must not jump to
  it.
- Keys on the Analysis window go through the same `onKey` as the operator window: app shortcuts,
  cue navigation, and keys to the cue, gated on `m_gui.wantsKeyboard(window)` /
  `wantsTextInput(window)` (which replace the `m_views->isGui(window) && m_gui.wants*()` pairs).
- `kAppShortcuts`: `cmd+i=inspector`, `cmd+a=analysis window`. Cmd+F / Cmd+W act only on a view
  (`m_views->viewOf(window) != nullptr`), so they are ignored on the Analysis window.
- Cmd+Q reaches GLFW's menu as today; the loop's `context.shouldClose()` reads the operator window.

### Placement (first show of each launch only)

Operator window's frame rect (`glfwGetWindowPos` + `glfwGetWindowSize` + `glfwGetWindowFrameSize`),
and the work area of the monitor holding its centre. Put the Analysis window to the right of the
operator frame with an 8-point gap if it fits in that work area; else to the left if that fits;
else top-left of the work area. Later shows keep wherever the user left it.

### Off-screen fix (both contexts)

Before each `Begin` of a free-floating ImGui window: `SetNextWindowSizeConstraints(minimum,
display size)`. After `Begin`: if any part of the window is outside the display, `SetWindowPos` to
the nearest position inside it (window larger than the display after the cap cannot happen). Runs
every frame, so a startup position from `imgui.ini` or a display that shrank is corrected at once,
while a window the user drags stays where it is dropped as long as it is on the display.
`keepInspectorOnScreen`, `placeInspectorWindow`'s `target_pos` static and `m_last_display_size`
go. The `FirstUseEver` default position/size stay.

### Shutdown

`cvglGUI::shutdown`: analysis context first — its GL context current, `ImGui_ImplOpenGL3_Shutdown`,
`ImGui_ImplGlfw_Shutdown`, ImPlot then ImGui context destroyed, `glfwDestroyWindow` — then the
operator context as today, leaving the operator GL context current. Runs where it runs today
(`stop()`), before `cvglViews` closes view 0, which the Analysis window shares objects with.
After `shutdown`, `buildAnalysis` / `presentAnalysis` / `wants*` are no-ops / false.

## Docs to update with the change

CHANGELOG (Cmd+I / Cmd+A swap, Analysis window), ARCHITECTURE.md (GUI section and §2 summary:
two contexts, the window is not a view), CLAUDE.md only if it names the Plots window or Cmd+A
(grep), docs/lua-core-health-check.md if it names either.

## Verify by hand (cannot be unit-tested)

1. Typing into a field in each window: the keys go to that field and not to cues; in the other
   window they go to cues.
2. Plot click opens the Analysis window beside the operator window; closing it with the red
   button hides it; Cmd+A brings it back where it was.
3. Frame rate with the Analysis window shown, hidden, and covered: the boot `[views]` pacing is
   unchanged (compare the inspector's frame-time line with it hidden).
4. Inspector dragged half off the bottom, app restarted: it comes back fully on screen.
5. Quit with the Analysis window open: clean exit, no GL errors.

## Decided against

- **ImGui multi-viewport** for the second window: viewports create and swap OS windows on ImGui's
  terms, and a waiting swap on a second window disturbs pacing (output-plan).
- **A state file or config key** for the Analysis window's position/size/layout: not now; placement
  is recomputed per launch. Its context has no `imgui.ini` for the same reason.
- **Docking inside the Analysis window** (DockSpace + DockBuilder): a layout worth docking is a
  layout worth saving, which is the state file above. A resizable two-column table instead.
- **Making it a `cvglViews` view**: views show the picture, take part in pacing and fullscreen;
  this window does none of that.
- **A Python/TUI analysis tool**: ImGui for live mapping work; Python only for offline study of a
  logged take.

## Also in this change

- `/cv/resize` moves from the "Main" registration to "CV Analysis" (`initMainParamHandlers`), so it
  appears in both windows. Its address and behaviour are unchanged.
