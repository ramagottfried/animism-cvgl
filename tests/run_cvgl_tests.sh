#!/bin/sh
# Runs cvgl_tests from build/ (its fixtures and lua-lib copies are relative paths there), under
# a timeout, with the full log in build/cvgl_tests.log and only a summary on stdout.
#
# Invoke it exactly as `./tests/run_cvgl_tests.sh` from the repo root, never through a pipe,
# a redirect or a `cd ... &&`: that call text is what the Bash sandbox's excludedCommands entry
# matches, and test_gl_feedback hangs inside the sandbox (no window server).
#
# CVGL_TEST_TIMEOUT overrides the timeout in seconds (default 300). Build first:
#   cmake --build build --target cvgl_tests -j

cd "$(dirname "$0")/../build" || exit 1
if [ ! -x ./cvgl_tests ]; then
  echo "build/cvgl_tests not found; run: cmake --build build --target cvgl_tests -j"
  exit 1
fi

timeout="${CVGL_TEST_TIMEOUT:-300}"
log=cvgl_tests.log
perl -e 'my $t = shift; alarm $t; exec @ARGV or die "exec failed: $!\n"' \
  "$timeout" ./cvgl_tests > "$log" 2>&1
status=$?

grep -n "FAILED\|SKIP" "$log"
if [ "$status" -eq 142 ]; then
  echo "TIMED OUT after ${timeout} s, last test started:"
  grep -n "^--- " "$log" | tail -1
  echo "(test_gl_feedback hangs inside the Bash sandbox: was this run excluded from it?)"
else
  tail -3 "$log"
fi
echo "exit $status; full log: build/$log"
exit "$status"
