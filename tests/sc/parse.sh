#!/usr/bin/env bash
# Checks that .scd files parse, through the SuperCollider repo's test/parse.sh
# (SC_ROOT, default ~/Documents/SuperCollider). Call it bare from the repo root:
# ./tests/sc/parse.sh file.scd [more.scd ...]
SC_ROOT="${SC_ROOT:-$HOME/Documents/SuperCollider}"
export SC_ROOT
if [[ ! -x "$SC_ROOT/test/parse.sh" ]]; then
  echo "SuperCollider repo not found at $SC_ROOT (set SC_ROOT)"
  exit 127
fi
exec "$SC_ROOT/test/parse.sh" "$@"
