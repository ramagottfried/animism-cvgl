#!/bin/bash

DEFAULT_NAME="sc-dev" #"svg-score-player" # "sc-dev" # "apo-basic-send" #

# --cli: windowless lua_cli REPL (wrapped in rlwrap at launch) instead of the OpenGL app
if [[ "$1" == "--cli" ]]; then CVGL_BIN=lua_cli; shift; fi

PROJECT_NAME=${1:-$DEFAULT_NAME}

# Get the directory of this script (project root)
PROJECT_ROOT="$( cd "$( dirname "${BASH_SOURCE[0]}" )" && pwd )"

# Usage: ./launch_animism.sh [--cli] [project-name | path/to/project-folder]
# A bare name resolves to proj/<name>; an argument containing '/' (or an existing
# directory) is used as the project folder itself, wherever it lives on disk.
if [[ "$PROJECT_NAME" == */* || -d "$PROJECT_NAME" ]]; then
    if [ -d "$PROJECT_NAME" ]; then
        # Must be absolute: the script cd's into build/ before launching.
        PROJ_DIR="$(cd "$PROJECT_NAME" && pwd)"
    else
        PROJ_DIR="$PROJECT_NAME"
    fi
else
    PROJ_DIR="$PROJECT_ROOT/proj/$PROJECT_NAME"
fi

# Binary to run: lua_core (default) or lua_cli (windowless, see docs/lua-cli-plan.md),
# e.g. ./launch_animism.sh --cli sc-dev  (same as CVGL_BIN=lua_cli, plus rlwrap)
BIN="${CVGL_BIN:-lua_core}"

# Possible locations for the executable
PATHS=(
    "$PROJECT_ROOT/build/$BIN"
    "$PROJECT_ROOT/build/Release/$BIN"
    "$PROJECT_ROOT/build/servers/lua_core/$BIN"
    "$PROJECT_ROOT/build/bin/$BIN"
)

EXECUTABLE=""

for p in "${PATHS[@]}"; do
    if [ -f "$p" ]; then
        EXECUTABLE="$p"
        break
    fi
done

if [ -z "$EXECUTABLE" ]; then
    echo "Error: Could not find '$BIN' executable."
    echo "Please ensure you have built the project."
    exit 1
fi

# --- New Launch Logic ---

# 1. Determine Project Name (default: basic-test)

if [ ! -d "$PROJ_DIR" ]; then
    echo "Error: Project directory not found: $PROJ_DIR"
    echo "Available projects in proj/:"
    ls "$PROJECT_ROOT/proj"
    echo "(A path to a project folder anywhere on disk is also accepted.)"
    exit 1
fi

# 2. Smart Config Finding
# Priority 1: config.json
# Priority 2: *_config.json (take the first one found)

CONFIG_FILE=""

if [ -f "$PROJ_DIR/config.json" ]; then
    CONFIG_FILE="$PROJ_DIR/config.json"
else
    # Use glob expansion to find files ending in _config.json
    # We use ( ) to create an array, so we can count items and access the first one cleanly
    shopt -s nullglob
    POSSIBLE_CONFIGS=("$PROJ_DIR"/*_config.json)
    shopt -u nullglob

    if [ ${#POSSIBLE_CONFIGS[@]} -gt 0 ]; then
        CONFIG_FILE="${POSSIBLE_CONFIGS[0]}"
    fi
fi

if [ -z "$CONFIG_FILE" ]; then
    echo "Error: No configuration file (config.json or *_config.json) found in $PROJ_DIR"
    exit 1
fi

# 3. Launch
echo "Found executable at: $EXECUTABLE"
echo "Project Name:      $PROJECT_NAME"
echo "Project Dir:       $PROJ_DIR"
echo "Config File:       $CONFIG_FILE"

EXEC_DIR="$(dirname "$EXECUTABLE")"
echo "Launching from:    $EXEC_DIR"

cd "$EXEC_DIR"

# Lets the config loader resolve relative paths like "lua-lib/?.lua" against this
# repo's source tree when the project lives outside it.
export ANIMISM_ROOT="$PROJECT_ROOT"

# exec, not a plain call: the script's shell is replaced by the app, so Ctrl-C
# reaches the app's SIGINT handler directly with no wrapper left waiting behind
# it, and the app's exit status is the script's.
# lua_cli is a line-based REPL: rlwrap adds history and line editing (it forwards Ctrl-C).
if [[ "$BIN" == lua_cli ]] && command -v rlwrap >/dev/null; then
    exec rlwrap "./$BIN" "$CONFIG_FILE"
fi
exec "./$BIN" "$CONFIG_FILE"
