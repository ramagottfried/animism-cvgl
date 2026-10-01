#!/usr/bin/env bash
#
# Runs headless sclang tests.
#
#   ./tests/sc/run.sh                          # all test_*.scd
#   ./tests/sc/run.sh test_index_in_between    # one, with or without .scd
#
# Each test boots a real scsynth, so they run serially and take a few seconds
# each. A test signals its result by calling ~report(), which exits 0 or 1.
#
# Override the interpreter with SCLANG=/path/to/sclang if it lives elsewhere.

set -uo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SCLANG="${SCLANG:-/Applications/SuperCollider.app/Contents/MacOS/sclang}"
TIMEOUT="${SC_TEST_TIMEOUT:-120}"

# Which CLASSES exist comes from a config file, and a bare sclang gets neither
# the QUARKS nor lib/ -- only the default paths plus Extensions. That is enough
# for VBAP (an Extensions plugin) but not for ATK, which is a quark: without
# this every Atk/Hoa class is simply "not defined", with an error that points at
# the test rather than at the missing path. Same config the IDE and sclang-run.sh
# use. Override with SCLANG_CONF=/path/to/other.yaml, or SCLANG_CONF= for none.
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

# macOS has no coreutils timeout; perl's alarm is always available.
run_with_timeout() {
  perl -e 'alarm shift; exec @ARGV' "$TIMEOUT" "$@"
}

# A test that dies mid-run can leave its scsynth behind. Two costs: the next
# test's boot fights it for the port, and -- worse -- it inherits the test's
# stdout, so capturing output with $(...) waits on it forever, past the alarm
# that already killed sclang. So output goes to a file (nothing can hold a file
# "open" against us), and any scsynth that appeared since this script started
# is killed before and after every test. Servers that were ALREADY running --
# a live piece in the IDE -- are recorded here and never touched.
preexisting=" $(pgrep -x scsynth | tr '\n' ' ') "
kill_strays() {
  local pid killed=0
  for pid in $(pgrep -x scsynth); do
    [[ "$preexisting" == *" $pid "* ]] && continue
    kill -9 "$pid" 2>/dev/null && killed=$((killed + 1))
  done
  [[ $killed -gt 0 ]] && echo "  (killed $killed stray scsynth)"
  return 0
}
outfile="$(mktemp -t sc-test)"
trap 'rm -f "$outfile"; kill_strays >/dev/null' EXIT

if [[ $# -gt 0 ]]; then
  tests=()
  for arg in "$@"; do
    [[ "$arg" == *.scd ]] && tests+=("$HERE/$arg") || tests+=("$HERE/$arg.scd")
  done
else
  tests=("$HERE"/test_*.scd)
fi

failed=0
hazards=0
for t in "${tests[@]}"; do
  name="$(basename "$t" .scd)"
  if [[ ! -f "$t" ]]; then
    echo "== $name : NOT FOUND"
    failed=$((failed + 1))
    continue
  fi

  echo "== $name"
  # sclang prints a lot of boot noise; keep only harness lines and errors.
  # ${arr[@]+"${arr[@]}"} rather than "${arr[@]}": macOS ships bash 3.2, where
  # expanding an empty array under `set -u` is an unbound-variable error.
  kill_strays
  run_with_timeout "$SCLANG" ${SCLANG_ARGS[@]+"${SCLANG_ARGS[@]}"} "$t" < /dev/null > "$outfile" 2>&1
  status=$?
  kill_strays
  out="$(cat "$outfile")"

  echo "$out" | grep -E '^\s*(PASS|HAZARD|FAIL|\.)\s|^----|^ +[0-9]+ known defect|^ERROR|^EXCEPTION|Command line parse error'

  hazards=$((hazards + $(echo "$out" | grep -c '^\s*HAZARD\s')))

  if [[ $status -eq 142 ]]; then
    echo "  TIMEOUT after ${TIMEOUT}s"
    failed=$((failed + 1))
  elif [[ $status -ne 0 ]]; then
    failed=$((failed + 1))
  fi
  echo
done

if [[ $failed -gt 0 ]]; then
  echo "$failed test file(s) failed"
  exit 1
fi

if [[ $hazards -gt 0 ]]; then
  echo "no test failures, but $hazards known defect(s) still confirmed present"
  echo "see docs/sc-sequencing-plan.md"
else
  echo "all test files passed, no known defects present"
fi
