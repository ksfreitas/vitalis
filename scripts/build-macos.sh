#!/bin/sh
# Builds the Vitalis macOS app (Apple Silicon) into build/macos/Vitalis.app, or runs its unit tests.
# Run it from any directory.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

usage() {
  cat <<'USAGE'
Usage: scripts/build-macos.sh [--test] [--help]

Builds the Rust core and the Swift app, and copies Vitalis.app to build/macos/Vitalis.app.

  --test   Run the unit tests (xcodebuild test) instead of the release build. The environment variable
           VITALIS_TEST_ONLY (for example VitalisTests/MenuBarRendererTests) limits the run to those tests.
  --help   Show this text.

Needs macOS on Apple Silicon, Xcode (found through DEVELOPER_DIR, else /Applications/Xcode.app) and
Rust installed with rustup. When XcodeGen is installed the project is generated from
native/macos/project.yml first; otherwise the committed native/macos/Vitalis.xcodeproj is used.
USAGE
}

fail() {
  printf 'build-macos: %s\n' "$1" >&2
  exit 1
}

MODE=build
case "${1:-}" in
  "") ;;
  --help) usage; exit 0 ;;
  --test) MODE=test ;;
  *) usage >&2; exit 2 ;;
esac
if [ "$#" -gt 1 ]; then
  usage >&2
  exit 2
fi

[ "$(uname -s)" = "Darwin" ] || fail "This build requires macOS."
[ "$(uname -m)" = "arm64" ] || fail "This build targets Apple Silicon (arm64)."

# Xcode: the environment wins, then the default install location. The command line tools alone cannot
# build the app, so xcode-select is not trusted.
if [ -z "${DEVELOPER_DIR:-}" ]; then
  DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi
[ -d "$DEVELOPER_DIR" ] || fail "Xcode not found at $DEVELOPER_DIR. Install Xcode or set DEVELOPER_DIR."
export DEVELOPER_DIR

# Rust from rustup (Homebrew or the default install folder).
for dir in /opt/homebrew/opt/rustup/bin "$HOME/.cargo/bin"; do
  if [ -x "$dir/cargo" ]; then
    PATH="$dir:$PATH"
    break
  fi
done
export PATH
for tool in rustup cargo xcrun xcodebuild; do
  command -v "$tool" >/dev/null 2>&1 || fail "Missing $tool. Install Rust with rustup and Xcode."
done

cd "$ROOT"
rustup target add aarch64-apple-darwin

if command -v xcodegen >/dev/null 2>&1; then
  (cd native/macos && xcodegen generate --quiet)
fi
[ -d native/macos/Vitalis.xcodeproj ] || fail "native/macos/Vitalis.xcodeproj is missing. Install XcodeGen (brew install xcodegen)."

DERIVED="$ROOT/build/macos/DerivedData"

if [ "$MODE" = test ]; then
  xcodebuild -project native/macos/Vitalis.xcodeproj -scheme Vitalis -configuration Debug \
    -derivedDataPath "$DERIVED" ${VITALIS_TEST_ONLY:+"-only-testing:$VITALIS_TEST_ONLY"} test
  exit 0
fi

xcodebuild -project native/macos/Vitalis.xcodeproj -scheme Vitalis -configuration Release \
  -derivedDataPath "$DERIVED" build

APP="$DERIVED/Build/Products/Release/Vitalis.app"
[ -d "$APP" ] || fail "The build did not produce $APP."
rm -rf "$ROOT/build/macos/Vitalis.app"
ditto "$APP" "$ROOT/build/macos/Vitalis.app"
printf 'build-macos: %s\n' "build/macos/Vitalis.app"
