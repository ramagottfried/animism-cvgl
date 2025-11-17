# Lunar: A Lua-based Cueing Engine for Max/MSP

Lunar is a lightweight, modular framework for managing complex logic, state, and cueing for interactive projects in Max/MSP. It allows you to write your creative logic in Lua, decoupled from the core engine, enabling faster development, easier testing, and more organized projects.

## Features

*   **Modular Architecture:** Separates the reusable engine (`lunar/`) from your piece-specific creative code (`cues/`).
*   **Stateful Cueing:** Cues are simple Lua tables with `init()` (runs once) and `update()` (runs every frame) functions.
*   **Automatic State Sanitization:** Defines a default "schema" for your data and automatically merges live input from Max on every frame, preventing errors from missing data.
*   **Designed for Git:** Intended to be included in your projects as a git submodule, allowing you to easily share the core engine across multiple pieces.
*   **Command-Line Testing:** Includes a test harness (`test_runner.lua`) to run and debug your entire cueing logic from the terminal, without needing to open Max/MSP.

## Project Structure

A typical project using Lunar is structured as follows. The `lunar` directory is the submodule, and the other files are specific to your piece.

```
/your_piece_project/
├── main.lua                 # Main entry point: configures and loads everything.
├── test_runner.lua          # Script for testing your logic from the terminal.
├── cues/                    # Folder for all your creative logic.
│   ├── set-cue-order.lua    # Defines the sequence of your cues.
│   └── intro.lua            # An example cue file.
└── lunar/                   # The Lunar engine (added as a git submodule).
    ├── engine/
    ├── lib/
    └── ...
```

## Getting Started

1.  **Add Lunar as a Submodule:** In your main project's directory, add Lunar.
    ```sh
    git submodule add <your-lunar-repo-url> lunar
    ```

2.  **Create `main.lua`:** This is the entry point for `o.luajit`. It wires the engine to your cues.

3.  **Create Your Cues:** In the `cues/` directory, create a `set-cue-order.lua` file and your individual cue files.

4.  **Load in Max/MSP:** Create an `[o.luajit main]` object. Send it a master `metro` and your bundled `odot` data.

## Testing

You can test your entire logic system without opening Max. The `test_runner.lua` script simulates the Max environment.

1.  **Configure `test_runner.lua`:** Modify the `mock_input` table to simulate different sensor values or cue changes.
2.  **Run from Terminal:**
    ```sh
    luajit test_runner.lua
    ```
    You will see the output from your cue logic printed directly to the console.

---

## Architectural Overview

This section outlines the role of each component in the system.

### 1. Max/MSP Patch

*   **Role:** The Host Environment.
*   **Responsibilities:**
    *   **Gathers I/O:** Collects all data from MIDI controllers, audio analysis, sensors, UI, etc.
    *   **Bundles Data:** Uses `OSC/odot` to aggregate all live inputs into a single bundle.
    *   **Drives the Clock:** A master clock triggers the system at a continuous rate.
    *   **Calls Lua:** On every tick, sends the data bundle to lua (`o.luajit`) and calls the global `proc` function.
    *   **Performs Actions:** Receives OSC messages from Lua and routes them to DSP (`vst~`, `svf~`), visuals, etc.

### 2. `o.luajit` Object

*   **Role:** The Bridge between Max and Lua.
*   **Responsibilities:**
    *   **Loads Script:** Loads the main entry point (e.g., `[o.luajit main]`).
    *   **Translates Data:** Converts the `odot` bundle into a nested Lua table and vice-versa.
    *   **Calls `proc`:** Finds and executes the global `proc(input)` function in the Lua environment.

### 3. `main.lua`

*   **Role:** The Piece-Specific Conductor.
*   **Responsibilities:**
    *   **Defines Schema:** Contains the `default_state_json` string, which defines the complete "shape" of all expected data.
    *   **Loads Cues:** `require`s all cue files listed in `cues/set-cue-order.lua`.
    *   **Configures Engine:** Creates an instance of the `ProcessManager` and injects the schema, cues, and cue order.
    *   **Defines `proc`:** Defines the global `proc` function, whose only job is to delegate the call to the engine instance.

### 4. `lunar/engine/ProcessManager.lua`

*   **Role:** The Core Engine (The Framework).
*   **Responsibilities:**
    *   **Parses Schema:** Parses the `default_state_json` string *once* on initialization.
    *   **Sanitizes State:** On every frame, creates a clean `state` table by deep-copying the default schema and merging the live input from Max over it. This `state` table is also prepared to support vector-like operations on its nested tables.
    *   **Manages Time:** Tracks cue `startTime` and calculates `elapsed` time.
    *   **Manages Cues:** Calls the `init(state)` and `update(state)` functions on the active cue, passing in the clean, sanitized `state` table.
    *   **Merges Output:** Collects OSC messages from `init` and `update` and returns them to Max.

### 5. `cues/*.lua` Files

*   **Role:** The Creative Logic.
*   **Responsibilities:**
    *   **Define `init(state)`:** A function that runs once when the cue starts. Used for setting initial values.
    *   **Define `update(state)`:** A function that runs every frame. This is where all continuous mappings and logical decisions live.
    *   **Be Pure:** These files are *purely* logic. They do no unpacking or sanitizing. They simply read from the provided `state` table (which supports vector operations on its tables) and return a table of OSC commands.

### 6. `lunar/lib/*.lua`

*   **Role:** The Utility Toolkit (The Library).
*   **Responsibilities:**
    *   Provides a collection of independent, reusable modules like `utils.lua` (helper functions), `json.lua` (parser), and `WFS.lua` (spatial audio calculations).
    *   Has no knowledge of the engine or cues; it just provides tools.