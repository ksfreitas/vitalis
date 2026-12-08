#!/bin/sh
# Smoke test of the macOS release zip. It unpacks the zip into a new temporary folder, checks the bundle and its
# signature, runs the app against a temporary data folder and checks where the app wrote. It never writes into the
# repository. Run it from any directory.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BUNDLE_ID=com.vitalis.monitor
SUPPORT_DIR="$HOME/Library/Application Support/Vitalis"

usage() {
  cat <<'USAGE'
Usage: packaging/macos/smoke-test.sh [--help] [zip]

Tests a release zip made by packaging/macos/build-app.sh. Without an argument the zip is
dist/Vitalis-<version>-macos-arm64.zip, for the version in the root Cargo.toml.

  1. Checks the zip against its .sha256 file.
  2. Unpacks the zip into a new temporary folder.
  3. Checks the bundle identifier, the version and the signature (codesign --verify --deep --strict).
  4. Runs the app with VITALIS_DATA_DIR set to an empty temporary folder and --exit-after 4. It must exit 0 and
     write capabilities.json, history.vtr and state.json into that folder.
  5. Checks that ~/Library/Application Support/Vitalis is the same before and after the run: the same entries,
     sizes and modification times. A folder that did not exist must still not exist.
  6. Removes the temporary folder.

It refuses to start while another Vitalis process runs, because step 5 would then see that process's files.

  --help   Show this text.

Needs macOS on Apple Silicon and the tools that build-app.sh uses.
USAGE
}

fail() {
  printf 'smoke-test: %s\n' "$1" >&2
  exit 1
}

case "${1:-}" in
  --help) usage; exit 0 ;;
  -*) usage >&2; exit 2 ;;
esac
if [ "$#" -gt 1 ]; then
  usage >&2
  exit 2
fi

[ "$(uname -s)" = "Darwin" ] || fail "This test requires macOS."
[ "$(uname -m)" = "arm64" ] || fail "This test targets Apple Silicon (arm64)."
for tool in awk codesign ditto find grep pgrep ps shasum sort stat; do
  command -v "$tool" >/dev/null 2>&1 || fail "Missing $tool."
done
[ -x /usr/libexec/PlistBuddy ] || fail "Missing /usr/libexec/PlistBuddy."

# Version: [workspace.package] in the root Cargo.toml, the same value build-app.sh checks the bundle against.
VERSION=$(awk '
  /^\[/ { in_table = ($0 == "[workspace.package]"); next }
  in_table && /^version[[:space:]]*=/ {
    value = $0
    sub(/^[^"]*"/, "", value)
    sub(/".*$/, "", value)
    print value
    exit
  }
' "$ROOT/Cargo.toml")
printf '%s\n' "$VERSION" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$' \
  || fail "No X.Y.Z version under [workspace.package] in Cargo.toml (found: '$VERSION')."

ZIP_ARG=${1:-$ROOT/dist/Vitalis-$VERSION-macos-arm64.zip}
[ -f "$ZIP_ARG" ] || fail "Zip not found: $ZIP_ARG. Run packaging/macos/build-app.sh first, or pass the zip path."
ZIP_DIR=$(CDPATH= cd -- "$(dirname -- "$ZIP_ARG")" && pwd)
ZIP_NAME=$(basename -- "$ZIP_ARG")
ZIP="$ZIP_DIR/$ZIP_NAME"

# Step 1: checksum.
[ -f "$ZIP.sha256" ] || fail "SHA-256 file is missing: $ZIP.sha256"
(cd "$ZIP_DIR" && shasum -a 256 -c "$ZIP_NAME.sha256" >/dev/null) \
  || fail "The zip does not match $ZIP.sha256."
echo "smoke-test: SHA-256 matches"

# Only one Vitalis process may run, because step 5 looks at the shared Application Support folder.
if pgrep -x Vitalis >/dev/null 2>&1; then
  fail "A Vitalis process is running. Quit it first, then run the test again."
fi

TMP=$(mktemp -d "${TMPDIR:-/tmp}/vitalis-smoke.XXXXXX")
APP_PID=""
cleanup() {
  if [ -n "$APP_PID" ]; then
    kill "$APP_PID" 2>/dev/null || true
  fi
  rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

# Lists the Application Support folder with sizes and modification times, sorted, or nothing when it is absent.
# find writes to a file first, so that its status is checked: without pipefail, a pipeline reports the status of
# sort and hides a failure of find. The file lives in $TMP, which the cleanup trap removes.
snapshot() {
  if [ -e "$SUPPORT_DIR" ]; then
    SNAPSHOT_LIST="$TMP/snapshot-list.txt"
    find "$SUPPORT_DIR" -exec stat -f '%N|%z|%m' {} + >"$SNAPSHOT_LIST" \
      || fail "Cannot list $SUPPORT_DIR."
    LC_ALL=C sort "$SNAPSHOT_LIST"
    rm -f "$SNAPSHOT_LIST"
  fi
}

# Step 2: unpack.
mkdir "$TMP/unpacked"
ditto -x -k "$ZIP" "$TMP/unpacked"
APP="$TMP/unpacked/Vitalis.app"
[ -d "$APP" ] || fail "The zip has no Vitalis.app at its root."
[ -x "$APP/Contents/MacOS/Vitalis" ] || fail "The bundle has no executable Vitalis."
echo "smoke-test: unpacked $ZIP_NAME"

# Step 3: bundle identifier, version and signature.
PLIST="$APP/Contents/Info.plist"
BUILT_ID=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$PLIST") || BUILT_ID=""
BUILT_VERSION=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$PLIST") || BUILT_VERSION=""
[ "$BUILT_ID" = "$BUNDLE_ID" ] || fail "The bundle identifier is '$BUILT_ID', expected '$BUNDLE_ID'."
[ "$BUILT_VERSION" = "$VERSION" ] || fail "The bundle version is '$BUILT_VERSION', expected '$VERSION'."
codesign --verify --deep --strict "$APP" || fail "The code signature does not verify."
echo "smoke-test: bundle $BUNDLE_ID $BUILT_VERSION, signature verifies"

# Step 4: run the app with a temporary data folder. It must exit by itself, with status 0, within 60 seconds.
DATA="$TMP/data"
mkdir "$DATA"
snapshot > "$TMP/support-before.txt"
VITALIS_DATA_DIR="$DATA" "$APP/Contents/MacOS/Vitalis" --exit-after 4 >"$TMP/app.log" 2>&1 &
APP_PID=$!
waited=0
while :; do
  # A zombie (state Z) has exited; kill -0 would still succeed for it, so ps is asked instead.
  state=$(ps -o stat= -p "$APP_PID" 2>/dev/null || true)
  case "$state" in
    ""|Z*) break ;;
  esac
  [ "$waited" -lt 60 ] || fail "The app did not exit within 60 seconds."
  sleep 1
  waited=$((waited + 1))
done
status=0
wait "$APP_PID" || status=$?
APP_PID=""
[ "$status" -eq 0 ] || fail "The app exited with status $status. Its log: $TMP/app.log"
echo "smoke-test: the app ran with --exit-after 4 and exited 0"

for name in capabilities.json history.vtr state.json; do
  [ -s "$DATA/$name" ] || fail "$name was not written to the data folder."
done
echo "smoke-test: capabilities.json, history.vtr and state.json were written to the data folder"

# Step 5: nothing in the shared Application Support folder changed.
snapshot > "$TMP/support-after.txt"
if ! cmp -s "$TMP/support-before.txt" "$TMP/support-after.txt"; then
  diff "$TMP/support-before.txt" "$TMP/support-after.txt" >&2 || true
  fail "$SUPPORT_DIR changed during the run. The data folder override was not used."
fi
echo "smoke-test: $SUPPORT_DIR unchanged"

echo "smoke-test: passed ($BUNDLE_ID $VERSION, $ZIP_NAME)"
