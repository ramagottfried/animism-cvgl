# System Architecture: `animism-cvgl`

This document outlines the architecture of the rendering engine, focusing on the roles and responsibilities of each major component and the key data flows that drive the system.

## 1. Core Design Philosophy

The architecture is built on several key software engineering principles:

*   **Separation of Concerns:** Each class has a single, well-defined responsibility.
    *   `cvgl_lua_MainProcess`: Handles application logic, user input, and network I/O (OSC).
    *   `cvglScene`: Manages the state of all renderable objects and acts as a high-level API for the `MainProcess`.
    *   `cvglRenderer`: A stateless "worker" responsible only for executing OpenGL draw commands.
    *   `ShaderSpec`: An "expert" blueprint that encapsulates all knowledge about a specific shader program.

*   **Data-Driven Design:** The system is configured through data rather than hardcoded logic. `Drawable` objects are defined by `ShaderSpec` blueprints, and their state is held in simple `Attributes` structs.

*   **Polymorphism:** A common base class, `cvglObjectBase`, provides a unified interface for different types of geometry (e.g., standard triangulated meshes, extruded lines). This allows the `Scene` and `Renderer` to handle them without needing to know the specific concrete type.

*   **Service Discovery:** The `IControllable` and `ParameterDef` pattern creates a self-documenting system where subsystems can "advertise" their controllable parameters. This decouples the `MainProcess` from the implementation details of the `Scene` and `cvglCV` modules.

## 2. Key Components & Responsibilities

### a. `cvgl_lua_MainProcess` - The Application Controller

*   **Responsibility:** To act as the high-level "director" of the application. It is the only component that should have knowledge of external inputs like OSC, user input, and camera feeds.
*   **Key Interactions:**
    *   **Owns** the `cvglScene` and `cvglContext`.
    *   In its `init` phase, it **discovers** all controllable parameters from its subsystems (`Scene`, `CV`) by calling `getParameters()` on them and builds a central dispatcher map (`m_param_handlers`).
    *   In its `draw` loop, it performs two high-level actions:
        1.  `m_scene->updateFromAnalysis(...)`: Hands off the latest CV results to the `Scene`.
        2.  `m_scene->render(...)`: Tells the `Scene` to draw the current frame.
    *   It translates incoming OSC messages into calls on the appropriate handler function from its dispatcher map.

### b. `cvglScene` - The World Model

*   **Responsibility:** To manage the state of everything that can be rendered. It is the single source of truth for the "world" and provides a high-level API for the `MainProcess`.
*   **Key Interactions:**
    *   **Owns** the `cvglRenderer`, all `Drawable` objects, all `ShaderSpec` blueprints, and all `cvglShader` programs.
    *   **`init()`:** Creates the `Renderer`, defines the `ShaderSpec`s, loads the shaders, and registers all the `Drawable` objects that will exist in the world (e.g., `frame`, `auto_contour`, `auto_hull`).
    *   **`updateFromAnalysis()`:** Encapsulates the logic for updating the scene based on CV data. It clears old dynamic geometry, loops through analysis results, calls `updateGeometry` on the appropriate `Drawable` objects, and finally calls `uploadAllDynamic()`.
    *   **`render()`:** Encapsulates the logic for rendering a frame. It sorts the `Drawable` objects by draw order and passes them to the `Renderer`.
    *   **`getParameters()`:** Implements the `IControllable` interface. It assembles a complete list of controllable parameters by querying the `ShaderSpec`s and adding its own object-level controls (like `/contour/enable`).

### c. `cvglRenderer` - The Stateless Worker

*   **Responsibility:** To be a pure, stateless "worker" that takes a list of objects and draws them. It has **no knowledge** of specific shader types, uniform names, or application logic.
*   **Key Interactions:**
    *   Its `draw()` method receives a list of `Drawable` objects, a map of `ShaderSpec`s, and the current `RenderContext`.
    *   It iterates through the drawables and performs a simple, generic loop for each one:
        1.  Gets the correct `cvglShader` program.
        2.  Gets the correct `ShaderSpec` blueprint.
        3.  Calls `current_shader->use()`.
        4.  Sets common uniforms like the `transform_matrix`.
        5.  Delegates to the expert: `spec->setupUniforms(...)`.
        6.  Binds the texture (if any).
        7.  Calls `mesh->draw()`.

### d. The `ShaderSpec` Hierarchy - The Experts

*   **Responsibility:** Each concrete `ShaderSpec` (e.g., `SolidShaderSpec`, `LineExtrudeShaderSpec`) is the "expert" on a single shader program. It acts as a self-contained blueprint.
*   **Key Interactions:**
    *   **`createShader()`:** Knows the file paths for its vertex and fragment shaders.
    *   **`createAttributes()`:** Knows the structure of the uniform data its shader requires and provides a factory to create it.
    *   **`setupUniforms()`:** This is the most critical method. It knows the exact names and data types of its uniforms. It takes a generic `Attributes*` pointer, safely casts it to its own concrete `Attributes` type, and makes the specific `shader->set...()` calls.
    *   **`getParameterDefs()`:** Advertises the OSC-controllable parameters for its shader (e.g., `color`, `width`), providing the address fragment, description, and the "setter factory" logic.

### e. The `cvglObject` Hierarchy - The Geometry Containers

*   **Responsibility:** To manage the vertices and indices for a piece of geometry and handle its upload to the GPU.
*   **Key Interactions:**
    *   The `cvglObjectBase` class defines the polymorphic interface, most importantly the pure virtual `update()` method.
    *   `cvglStandardObject` implements `update()` to handle batches of polygons, perform triangulation using `earcut`, and manage both vertex and index buffers.
    *   `cvglLineObject` implements `update()` to handle batches of polygons (usually just one for a single hull) and generate the extruded vertices required by the `line_extrude.vs` shader.

---

## 3. Key Data Flows

### a. Data Flow: Parameter Discovery (Startup)

This flow shows how controllable parameters are collected at startup:

```
[MainProcess::initMainParamHandlers()]
 |
 +--> Create list of IControllable subsystems:
 |     - m_scene (cvglScene)
 |     - this (cvglCV via inheritance)
 |
 +--> for each IControllable:
       |
       +--> [getParameters()]
            |
            +-- [cvglCV::getParameters()]
            |    |
            |    +--> Returns: /use/preprocess, /threshold, /size/min, /gauss/sigma, etc.
            |
            +-- [cvglScene::getParameters()]
                 |
                 +--> for each Drawable in m_drawables:
                 |     |
                 |     +--> Find its ShaderSpec (e.g., LineExtrudeShaderSpec)
                 |     |
                 |     +--> [spec->getParameterDefs()]
                 |          |
                 |          +--> Returns: { "color", "width", ... } with setter factories
                 |     |
                 |     +--> Build full address: "/" + obj_name + "/" + param
                 |          e.g., "/hull/color", "/hull/width"
                 |
                 +--> Add object-level params: /contour/enable, /hull/enable, etc.
 |
 +--> All params collected into m_param_handlers (unordered_map<address, setter>)
```

**Result:** A single O(1) lookup dispatches any OSC address to its handler.

### b. Data Flow: Rendering a Frame

This flow describes the sequence of calls to render a single frame.

```
[MainProcess::draw()]
 |
 +-> [cvglContext::getRenderContext()] -> returns RenderContext
 |
 +-> [cvglScene::render(transform, context)]
      |
      +-> [sortDrawables()]
      |
      +-> [cvglRenderer::draw(drawables, specs, transform, context)]
           |
           +-> for each Drawable 'd':
                |
                | 1. getShader(d->shader_name)
                | 2. getSpec(d->shader_name)
                | 3. shader->use()
                | 4. shader->setMat4("transform_matrix", ...)
                | 5. spec->setupUniforms(shader, d->attributes, context)  // The expert sets its uniforms
                | 6. texture->bind()
                | 7. mesh->draw()                                         // The mesh draws itself
```

### c. Data Flow: Handling an OSC Message (e.g., `/hull/width`)

This flow describes how a parameter change is processed.

```
[MainProcess::receivedBundle()]
 |
 +-> Finds "/hull/width" in `m_param_handlers` map.
 |
 +-> Executes the associated `final_setter` lambda.
      |
      | // This lambda was created during init and has captured the necessary pointers.
      | // It executes the logic defined inside the `LineExtrudeShaderSpec`.
      |
      +-> [setter_factory logic]
           |
           | 1. `attrs_untyped` (a void*) is cast to `LineExtrudeShaderSpec::Attributes*`.
           | 2. The `width` member of that specific Attributes object is set to the new float value.
```

---

## 4. Extensibility: How to Add a New Shader

The architecture is designed to be easily extensible. To add a completely new shader with new controllable parameters, you only need to:

1.  Create a new `MyNewShaderSpec` class in `StandardShaderSpecs.hpp`, inheriting from `ShaderSpec`.
2.  Implement its `createShader`, `createAttributes`, `setupUniforms`, and `getParameterDefs` methods.
3.  Add it to the `m_shader_specs` map in `cvglScene::defineShaderSpecs`.
4.  Register a `Drawable` that uses its `tag::Name` in `cvglScene::init`.

The rest of the system (`MainProcess`, `Renderer`, OSC handling) will automatically discover and use the new shader without any further modification.

---

## 5. Project Configuration & Cue System

### a. Project Structure

Projects are stored in `proj/<project-name>/` directories. Each project contains:

```
proj/my-show/
├── config.json          # Main configuration file
├── set-cue-order.lua    # Ordered list of cue names (hot-reloadable)
├── cue_1.lua            # Individual cue files
├── cue_2.lua
├── shaders/             # Project-specific shaders (optional)
└── assets/              # Project-specific assets (optional)
```

### b. Configuration (`config.json`)

The main configuration file defines all runtime settings:

```json
{
  "osc": {
    "receive_port": 8888,
    "send_port": 9999,
    "send_ip": "127.0.0.1"
  },
  "lua": {
    "package_paths": ["lua-lib/?.lua", "lua-lib/lib/?.lua"],
    "default_cue": 1,
    "cue_directory": "./",
    "cue_order_file": "set-cue-order",
    "clock_rate": 1000
  },
  "ui": {
    "keyboard": "lua-lib/keyboard/keyboard_map.lua",
    "midi": {
      "nanoKONTROL2": "lua-lib/midi/nanoKONTROL2.lua"
    }
  },
  "paths": {
    "shader_directory": "./shaders/"
  },
  "cameras": [...]
}
```

**Key sections:**
- **`lua`**: Lua runtime settings, package paths, cue configuration
- **`ui`**: Input device mappings (keyboard, MIDI controllers)
- **`cameras`**: Camera/video source configuration
- **`osc`**: Network communication settings

### c. Cue System Architecture

The cue system is managed by `LuaShowRunner` with an embedded `CueManager`:

```
[LuaShowRunner] 
 |
 +-> [Embedded CueManager (Lua)]
 |    |
 |    +-> load_cue(index)
 |         |
 |         +-> require("set-cue-order")  // Hot-reloadable
 |         +-> cue_name = order[index]
 |         +-> require(cue_name)         // Hot-reloadable
 |
 |
 +-> [Drivers] 
 |    |
 |    +-> [Timer Thread] (periodic) ------+
 |    |                                   |
 |    +-> [Main Loop] (per frame) --------+---> driveCueTick() -> cue:update()
 |    |                                   |
 |    +-> [Event Handlers] (OSC/MIDI) ----+
 |
 +-> [File Watcher]
      |
      +-> Watches cue_directory for changes
      +-> Triggers m_cue_needs_reload flag
```

**Cue Order File (`set-cue-order.lua`):**
```lua
return {
  "cue_1",    -- Index 1
  "cue_2",    -- Index 2
  "intro",    -- Index 3 (can use any name)
}
```

**Cue File Structure:**
```lua
-- cue_1.lua
local cue = {}

function cue.init(outputBundle, stateBundle, pieceTime)
  -- Called once when cue starts
  return { ["/some/param"] = 0.5 }
end

function cue.update(event, analysis, output, state, cueTime, pieceTime, source)
  -- Called every frame/tick/event
  -- 'output' is a MapOSC object to write commands to
  output:add("/output/param", value)
end

return cue
```

---

## 6. Input Mapping System

### a. Keyboard Mappings

Keyboard shortcuts are defined in Lua configuration files:

```lua
-- keyboard_map.lua
return {
  [1] = { action = "cue", value = 1 },
  [2] = { action = "cue", value = 2 },
  ["="] = { action = "cue_next" },
  ["-"] = { action = "cue_prev" },
  r = { action = "reload_cue" },
}
```

**Supported actions:**
- `cue` (with `value`) - Jump to specific cue number
- `cue_next` - Advance to next cue
- `cue_prev` - Go to previous cue
- `reload_cue` - Reload current cue from disk

### b. MIDI Mappings

MIDI controllers are mapped via Lua configuration:

```lua
-- nanoKONTROL2.lua
return {
  channels = {
    [1] = {
      cc = {
        [0] = { type = "fader", name = "fader_1" },
        [16] = { type = "knob", name = "knob_1" },
        [32] = { type = "button", name = "solo_1", action = "/cue +1" },
      }
    }
  }
}
```

**Key concepts:**
- Multiple devices supported simultaneously
- Each device maps to a Lua configuration file
- CC values become `/midi/<name>` OSC messages
- `action` field triggers OSC commands directly

---

## 7. Lua Library Structure (`lua-lib/`)

The shared Lua library provides utilities and input mappings:

```
lua-lib/
├── lib/              # Utility modules
│   ├── easing.lua    # Animation easing functions
│   ├── utils.lua     # General utilities
│   └── ...
├── keyboard/         # Keyboard mapping configs
│   └── keyboard_map.lua
├── midi/             # MIDI device mapping configs  
│   └── nanoKONTROL2.lua
└── main.lua          # Legacy entry point (deprecated)
```

**Note:** The `engine/` and `cues/` folders previously in lua-lib have been deprecated. The cue manager is now embedded in C++, and cues belong in project folders.