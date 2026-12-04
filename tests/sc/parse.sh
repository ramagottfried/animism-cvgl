#!/usr/bin/env bash
#
# Checks that .scd files parse, without booting a server (a few seconds):
#
#   ./tests/sc/parse.sh ~/Documents/SuperCollider/synths/envADSR.scd [more.scd ...]
#
# sclang discards a file with a misplaced `var` silently, so "it ran and printed
# nothing" proves nothing. This compiles each file's text and prints OK or
# REJECTED, with sclang's error under a rejected one. A synth body is checked up
# to its `// ==== dev ====` line; what follows is meant for the IDE, a block at a
# time. Exit 0 if every file compiles, 1 if any does not, 2 on bad arguments.
#
# REJECTED is a false alarm on two kinds of file that are not ONE expression: a
# file of several top-level ( ... ) blocks meant for the IDE, and a Classes/*.sc
# class file. What .compile catches and misses: "Checking a file parses, without
# booting anything" in ~/Documents/SuperCollider/CLAUDE.md.
#
# Call it bare, from the repo root: sclang cannot start inside the Bash sandbox,
# and the sandbox exclusion "./tests/sc/parse.sh *" matches only a bare call.

set -uo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCLANG="${SCLANG:-/Applications/SuperCollider.app/Contents/MacOS/sclang}"
TIMEOUT="${SC_PARSE_TIMEOUT:-30}"

# Same class path as run.sh: without the config, a quark class (ATK) reads as
# undefined and the file is REJECTED for the wrong reason.
if [[ -z "${SCLANG_CONF+x}" && -f "$HOME/Documents/SuperCollider/config.yaml" ]]; then
  SCLANG_CONF="$HOME/Documents/SuperCollider/config.yaml"
fi
SCLANG_ARGS=()
[[ -n "${SCLANG_CONF:-}" ]] && SCLANG_ARGS+=(-l "$SCLANG_CONF")

if [[ ! -x "$SCLANG" ]]; then
  echo "sclang not found at: $SCLANG"
  echo "set SCLANG=/path/to/sclang"
  exit 127
fi
if [[ $# -eq 0 ]]; then
  echo "usage: $0 file.scd [more.scd ...]"
  exit 2
fi

paths=()
for f in "$@"; do
  if [[ ! -f "$f" ]]; then
    echo "no such file: $f"
    exit 2
  fi
  paths+=("$(cd "$(dirname "$f")" && pwd)/$(basename "$f")")
done

outfile="$(mktemp -t sc-parse)"
trap 'rm -f "$outfile"' EXIT

# macOS has no coreutils timeout; perl's alarm is always available.
perl -e 'alarm shift; exec @ARGV' "$TIMEOUT" \
  "$SCLANG" ${SCLANG_ARGS[@]+"${SCLANG_ARGS[@]}"} "$HERE/lib/parse_check.scd" "${paths[@]}" \
  < /dev/null > "$outfile" 2>&1
status=$?

# Drop the class-library boot noise: everything before the first file's line.
awk '/^---- /{on=1} on' "$outfile"
if [[ $status -gt 1 ]]; then
  echo "sclang did not finish (exit $status; 142 is the ${TIMEOUT} s timeout). Its output:"
  tail -20 "$outfile"
fi
exit $status
