#!/bin/sh
# Builds the Vitalis macOS app (Apple Silicon), ad-hoc signs it and writes the release zip and its SHA-256 file to
# dist/. The app itself is built by scripts/build-macos.sh, which this script reuses. Run it from any directory.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)

usage() {
  cat <<'USAGE'
Usage: packaging/macos/build-app.sh [--help]

Builds the app with scripts/build-macos.sh, ad-hoc signs build/macos/Vitalis.app and writes, under dist/:

  Vitalis-<version>-macos-arm64.zip          release zip, the app folder at its root (ditto)
  Vitalis-<version>-macos-arm64.zip.sha256   "<sha256>  <zip file name>", lower case

The version is the one in [workspace.package] of the root Cargo.toml. The built Info.plist must carry the same
CFBundleShortVersionString, or the script stops. Before zipping, the bundle's file times are set to SOURCE_DATE_EPOCH
or, when that is unset, the time of the last commit. packaging/macos/README.md says what that makes reproducible.

The zip is not notarized. packaging/macos/smoke-test.sh checks it afterwards.

  --help   Show this text.

Needs macOS on Apple Silicon, Xcode (DEVELOPER_DIR, else /Applications/Xcode.app) and Rust installed with rustup.
USAGE
}

fail() {
  printf 'build-app: %s\n' "$1" >&2
  exit 1
}

case "${1:-}" in
  "") ;;
  --help) usage; exit 0 ;;
  *) usage >&2; exit 2 ;;
esac
if [ "$#" -gt 1 ]; then
  usage >&2
  exit 2
fi

[ "$(uname -s)" = "Darwin" ] || fail "This package requires macOS."
[ "$(uname -m)" = "arm64" ] || fail "This package targets Apple Silicon (arm64)."

# Xcode: the environment wins, then the default install location, as in scripts/build-macos.sh.
if [ -z "${DEVELOPER_DIR:-}" ]; then
  DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi
[ -d "$DEVELOPER_DIR" ] || fail "Xcode not found at $DEVELOPER_DIR. Install Xcode or set DEVELOPER_DIR."
export DEVELOPER_DIR

for tool in awk codesign date ditto find git grep shasum touch; do
  command -v "$tool" >/dev/null 2>&1 || fail "Missing $tool."
done
[ -x /usr/libexec/PlistBuddy ] || fail "Missing /usr/libexec/PlistBuddy."

# Version: [workspace.package] in the root Cargo.toml, the single source of the release version.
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

# Step 1: build. scripts/build-macos.sh checks the platform and the toolchain, and writes build/macos/Vitalis.app.
cd "$ROOT"
sh "$ROOT/scripts/build-macos.sh"
APP="$ROOT/build/macos/Vitalis.app"
[ -d "$APP" ] || fail "scripts/build-macos.sh did not produce $APP."

# Step 2: the built Info.plist must carry the release version.
BUILT_VERSION=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist" 2>/dev/null) \
  || BUILT_VERSION=""
[ "$BUILT_VERSION" = "$VERSION" ] \
  || fail "The built Info.plist has version '$BUILT_VERSION' but Cargo.toml has '$VERSION'. Update native/macos/Vitalis/Info.plist."

# Step 3: ad-hoc signature. It is not a Developer ID signature and the app is not notarized (see the README).
codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP"

# Step 4: fixed file times, so the zip does not change with the build day. The time comes from SOURCE_DATE_EPOCH or
# from the last commit. TZ=UTC keeps the stamp the same on every machine.
if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
  EPOCH=$SOURCE_DATE_EPOCH
else
  EPOCH=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null) || EPOCH=""
fi
printf '%s\n' "$EPOCH" | grep -Eq '^[0-9]+$' \
  || fail "No epoch time for the bundle: set SOURCE_DATE_EPOCH, or run from a git checkout with a commit."
STAMP=$(TZ=UTC date -r "$EPOCH" +%Y%m%d%H%M.%S)
find "$APP" -exec env TZ=UTC touch -h -t "$STAMP" {} +
codesign --verify --deep --strict "$APP"

# Step 5: the release zip and its checksum. ditto keeps the bundle's symbolic links and code signature. --norsrc
# leaves out the AppleDouble (._) entries that would otherwise appear as extra files in the zip.
DIST="$ROOT/dist"
ZIP_NAME="Vitalis-$VERSION-macos-arm64.zip"
mkdir -p "$DIST"
rm -f "$DIST/$ZIP_NAME" "$DIST/$ZIP_NAME.sha256"
TZ=UTC ditto -c -k --norsrc --keepParent "$APP" "$DIST/$ZIP_NAME"
(cd "$DIST" && shasum -a 256 "$ZIP_NAME" > "$ZIP_NAME.sha256")

printf 'build-app: zip %s\n' "$DIST/$ZIP_NAME"
printf 'build-app: sha256 %s\n' "$(cat "$DIST/$ZIP_NAME.sha256")"
