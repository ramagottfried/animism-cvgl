#!/usr/bin/env bash
# Runs this repo's tests/sc/test_*.scd through the SuperCollider repo's harness
# (SC_ROOT, default ~/Documents/SuperCollider). Arguments are the same as its
# test/run.sh. Call it bare from the repo root: ./tests/sc/run.sh [test_name ...]
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SC_ROOT="${SC_ROOT:-$HOME/Documents/SuperCollider}"
export SC_ROOT
if [[ ! -x "$SC_ROOT/test/run.sh" ]]; then
  echo "SuperCollider repo not found at $SC_ROOT (set SC_ROOT)"
  exit 127
fi
SC_TEST_DIR="$HERE" exec "$SC_ROOT/test/run.sh" "$@"
