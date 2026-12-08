#!/bin/sh
# Checks the macOS app icon: the generated icon set has the ten PNGs of a macOS icon at the right pixel sizes, and the
# built app carries the compiled icon (Contents/Resources/AppIcon.icns and Assets.car, CFBundleIconName in Info.plist).
# Usage: tools/tests/test-app-icon.sh [path/to/Vitalis.app]
# The app defaults to build/macos/Vitalis.app (made by scripts/build-macos.sh). Pass the app unpacked from the
# release zip to check the package. Needs macOS (sips, PlistBuddy).
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
SET="$ROOT/native/macos/Vitalis/Assets.xcassets/AppIcon.appiconset"
APP=${1:-"$ROOT/build/macos/Vitalis.app"}

fail() {
  printf 'test-app-icon: %s\n' "$1" >&2
  exit 1
}

command -v sips >/dev/null 2>&1 || fail "sips is missing (macOS only)."
[ -f "$ROOT/native/macos/Vitalis/Assets.xcassets/Contents.json" ] || fail "Assets.xcassets/Contents.json is missing"
[ -f "$SET/Contents.json" ] || fail "AppIcon.appiconset/Contents.json is missing"

# File name and pixel size of each of the ten images.
for entry in \
  icon_16x16@1x.png:16 icon_16x16@2x.png:32 \
  icon_32x32@1x.png:32 icon_32x32@2x.png:64 \
  icon_128x128@1x.png:128 icon_128x128@2x.png:256 \
  icon_256x256@1x.png:256 icon_256x256@2x.png:512 \
  icon_512x512@1x.png:512 icon_512x512@2x.png:1024; do
  name=${entry%%:*}
  want=${entry##*:}
  [ -f "$SET/$name" ] || fail "$name is missing from the icon set"
  grep -q "\"$name\"" "$SET/Contents.json" || fail "$name is not listed in AppIcon.appiconset/Contents.json"
  width=$(sips -g pixelWidth "$SET/$name" | awk '/pixelWidth/ { print $2 }')
  height=$(sips -g pixelHeight "$SET/$name" | awk '/pixelHeight/ { print $2 }')
  [ "$width" = "$want" ] && [ "$height" = "$want" ] \
    || fail "$name is ${width}x${height} px, expected ${want}x${want}"
done

# The built app.
[ -d "$APP" ] || fail "no app at $APP (run scripts/build-macos.sh first, or pass the app path)"
[ -f "$APP/Contents/Resources/AppIcon.icns" ] || fail "$APP has no Contents/Resources/AppIcon.icns"
[ -f "$APP/Contents/Resources/Assets.car" ] || fail "$APP has no Contents/Resources/Assets.car"
icon_name=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIconName' "$APP/Contents/Info.plist" 2>/dev/null) \
  || fail "$APP Info.plist has no CFBundleIconName"
[ "$icon_name" = "AppIcon" ] || fail "CFBundleIconName is '$icon_name', expected AppIcon"
# The menu-bar app stays out of the Dock unless the user turns that on.
agent=$(/usr/libexec/PlistBuddy -c 'Print :LSUIElement' "$APP/Contents/Info.plist" 2>/dev/null) || agent=""
[ "$agent" = "true" ] || fail "LSUIElement is '$agent', expected true"

printf 'test-app-icon: ok\n'
