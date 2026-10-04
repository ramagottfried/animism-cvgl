#!/bin/bash

DEFAULT_NAME="sc-dev" #"svg-score-player" # "sc-dev" # "apo-basic-send" #

PROJECT_NAME=${1:-$DEFAULT_NAME}

# Get the directory of this script (project root)
PROJECT_ROOT="$( cd "$( dirname "${BASH_SOURCE[0]}" )" && pwd )"

PROJ_DIR="$PROJECT_ROOT/proj/$PROJECT_NAME"

# Possible locations for the executable
PATHS=(
    "$PROJECT_ROOT/build/lua_core"
    "$PROJECT_ROOT/build/Release/lua_core"
    "$PROJECT_ROOT/build/servers/lua_core/lua_core"
    "$PROJECT_ROOT/build/bin/lua_core"
)

EXECUTABLE=""

for p in "${PATHS[@]}"; do
    if [ -f "$p" ]; then
        EXECUTABLE="$p"
        break
    fi
done

if [ -z "$EXECUTABLE" ]; then
    echo "Error: Could not find 'lua_core' executable."
    echo "Please ensure you have built the project."
    exit 1
fi

# --- New Launch Logic ---

# 1. Determine Project Name (default: basic-test)

if [ ! -d "$PROJ_DIR" ]; then
    echo "Error: Project directory not found: $PROJ_DIR"
    echo "Available projects in proj/:"
    ls "$PROJECT_ROOT/proj"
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

# exec, not a plain call: the script's shell is replaced by lua_core, so Ctrl-C
# reaches the app's SIGINT handler directly with no wrapper left waiting behind
# it, and the app's exit status is the script's.
exec ./lua_core "$CONFIG_FILE"
