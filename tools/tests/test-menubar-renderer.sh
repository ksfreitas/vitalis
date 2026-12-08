#!/bin/sh
# Runs the golden-image tests of the macOS menu bar renderer (VitalisTests/MenuBarRendererTests).
# Usage: tools/tests/test-menubar-renderer.sh
#   UPDATE_GOLDEN=1 tools/tests/test-menubar-renderer.sh   rewrites the goldens in native/macos/Tests/golden
#   (refused when the CI variable is set: the goldens are rewritten on a developer machine only)
# Needs macOS on Apple Silicon with Xcode, like scripts/build-macos.sh.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)

fail() {
  printf 'test-menubar-renderer: %s\n' "$1" >&2
  exit 1
}

[ -x "$ROOT/scripts/build-macos.sh" ] || [ -f "$ROOT/scripts/build-macos.sh" ] || fail "scripts/build-macos.sh is missing"

# A CI run must compare the goldens, never rewrite them. `CI+set` is true whenever the variable is set, even when empty.
if [ "${UPDATE_GOLDEN:-}" = "1" ] && [ -n "${CI+set}" ]; then
  fail "UPDATE_GOLDEN=1 is refused when CI is set: the goldens are not rewritten on CI"
fi

# xcodebuild hands an environment variable to the test process only with the TEST_RUNNER_ prefix.
if [ "${UPDATE_GOLDEN:-}" = "1" ]; then
  TEST_RUNNER_UPDATE_GOLDEN=1
  export TEST_RUNNER_UPDATE_GOLDEN
fi

LOG=$(mktemp "${TMPDIR:-/tmp}/vitalis-menubar-renderer.XXXXXX")
trap 'rm -f "$LOG"' EXIT INT TERM

VITALIS_TEST_ONLY=VitalisTests/MenuBarRendererTests
export VITALIS_TEST_ONLY

if ! sh "$ROOT/scripts/build-macos.sh" --test >"$LOG" 2>&1; then
  grep -E "error:|failed|Test Case .* failed|XCTAssert" "$LOG" | head -40 >&2 || true
  fail "the menu bar renderer tests failed (actual images: ${TMPDIR:-/tmp}/vitalis-golden-actual)"
fi

# A passing run must have run the renderer tests, not an empty filter.
grep -q "Test Suite 'MenuBarRendererTests' passed" "$LOG" || fail "MenuBarRendererTests did not run"
if [ "${UPDATE_GOLDEN:-}" = "1" ]; then
  printf 'test-menubar-renderer: goldens rewritten in native/macos/Tests/golden\n'
else
  printf 'test-menubar-renderer: ok\n'
fi
