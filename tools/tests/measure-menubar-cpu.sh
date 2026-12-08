#!/bin/sh
# Measures the CPU time of the built macOS app (Vitalis.app) over a short window.
# The menu bar configuration is fixed: seven visible indicators (the two network ones share one item):
# cpu chart, gpu bars, mem ring, disk:0 ring, net.down and net.up charts, tmp text; latency off, no popover.
# Usage: tools/tests/measure-menubar-cpu.sh [--app <path to Vitalis.app>] [--interval <1-10>]
#   [--warmup <seconds>] [--window <seconds>] [--max-percent <number>] [--output <file.md>]
#   Defaults: --app build/macos/Vitalis.app (under the repository root), --interval 1,
#   --warmup 10, --window 20, no limit, no output file. The report always goes to stdout.
#   --max-percent fails the run when the average is above that percentage of one core.
# A running Vitalis instance does not disturb the measured process (the PID is the child's),
# but quit it for a cleaner run. The run does not change the login item (VITALIS_NO_LOGIN_ITEM=1)
# and writes nothing into the repository, apart from the --output file. The measured app may still
# write its own preferences (UserDefaults, for example the time of the last update check).
# ps TIME has a resolution of 10 ms, so a 20 s window carries about 0.1 percentage point of error.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)

fail() {
  printf 'measure-menubar-cpu: %s\n' "$1" >&2
  exit 1
}

usage() {
  cat <<'USAGE'
Usage: tools/tests/measure-menubar-cpu.sh [--app <path to Vitalis.app>] [--interval <1-10>]
  [--warmup <seconds>] [--window <seconds>] [--max-percent <number>] [--output <file.md>]
USAGE
}

APP="$ROOT/build/macos/Vitalis.app"
INTERVAL=1
WARMUP=10
WINDOW=20
MAX=""
OUTPUT=""

# Every option takes the next argument as its value.
while [ $# -gt 0 ]; do
  case "$1" in
    -h | --help) usage; exit 0 ;;
    --app | --interval | --warmup | --window | --max-percent | --output) ;;
    *) fail "unknown option: $1" ;;
  esac
  [ $# -ge 2 ] || fail "$1 needs a value"
  [ -n "$2" ] || fail "$1 needs a non-empty value"
  case "$1" in
    --app) APP=$2 ;;
    --interval) INTERVAL=$2 ;;
    --warmup) WARMUP=$2 ;;
    --window) WINDOW=$2 ;;
    --max-percent) MAX=$2 ;;
    --output) OUTPUT=$2 ;;
  esac
  shift 2
done

# Integers with leading zeros are rejected: the values go into shell arithmetic and into the JSON.
case $INTERVAL in ''|0?*|*[!0-9]*) fail "--interval must be an integer from 1 to 10" ;; esac
if [ "$INTERVAL" -lt 1 ] || [ "$INTERVAL" -gt 10 ]; then
  fail "--interval must be an integer from 1 to 10"
fi
case $WARMUP in ''|0|0?*|*[!0-9]*) fail "--warmup must be a positive integer" ;; esac
case $WINDOW in ''|0|0?*|*[!0-9]*) fail "--window must be a positive integer" ;; esac
if [ -n "$MAX" ]; then
  awk -v m="$MAX" 'BEGIN { exit !(m ~ /^[0-9]+([.][0-9]+)?$/) }' || fail "--max-percent must be a number"
fi

BIN="$APP/Contents/MacOS/Vitalis"
[ -x "$BIN" ] || fail "app not found at $APP; run scripts/build-macos.sh first"

DATA=$(mktemp -d "${TMPDIR:-/tmp}/vitalis-measure.XXXXXX")

# Stops the app when it still runs, then removes the data folder. Runs on every exit.
cleanup() {
  if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null; then
    kill "$PID" 2>/dev/null || true
    wait "$PID" 2>/dev/null || true
  fi
  rm -rf "$DATA"
}
PID=""
trap cleanup EXIT
trap 'exit 1' INT TERM

# Seeded settings: the fixed menu bar configuration of the measurement.
cat >"$DATA/settings.json" <<EOF
{
  "schema": 1,
  "update_interval_s": $INTERVAL,
  "process_rows": 10,
  "start_at_login": false,
  "crisp_icon": false,
  "gpu_tray_mode": "busiest",
  "indicators": [
    {"id": "cpu", "visible": true, "style_windows": "number", "style_macos": "chart", "warn": 70.0, "crit": 90.0, "alert_color": true, "keep_history_hidden": true},
    {"id": "gpu", "visible": true, "style_windows": "number", "style_macos": "bars", "warn": 70.0, "crit": 90.0, "alert_color": true, "keep_history_hidden": true},
    {"id": "gtp", "visible": false, "style_windows": "number", "style_macos": "chart", "warn": 80.0, "crit": 90.0, "alert_color": true, "keep_history_hidden": true},
    {"id": "vram", "visible": false, "style_windows": "number", "style_macos": "chart", "warn": 70.0, "crit": 90.0, "alert_color": true, "keep_history_hidden": true},
    {"id": "mem", "visible": true, "style_windows": "number", "style_macos": "ring", "warn": 70.0, "crit": 90.0, "alert_color": true, "keep_history_hidden": true},
    {"id": "disk:0", "visible": true, "style_windows": "bar", "style_macos": "ring", "warn": 70.0, "crit": 90.0, "alert_color": true, "keep_history_hidden": true},
    {"id": "net.down", "visible": true, "style_windows": "number", "style_macos": "chart", "warn": null, "crit": null, "alert_color": true, "keep_history_hidden": true},
    {"id": "net.up", "visible": true, "style_windows": "number", "style_macos": "chart", "warn": null, "crit": null, "alert_color": true, "keep_history_hidden": true},
    {"id": "tmp", "visible": true, "style_windows": "number", "style_macos": "text", "warn": 80.0, "crit": 95.0, "alert_color": true, "keep_history_hidden": true}
  ],
  "disks": [{"slot": 0, "id": "", "label": "SSD"}],
  "latency": {"enabled": false, "target": "gateway"},
  "fps": {"enabled": false}
}
EOF

# Prints the cumulative CPU time of a process in milliseconds, or nothing when the process is gone.
# ps prints M:SS.cc or H:MM:SS.cc, in steps of 10 ms.
cpu_ms() {
  ps -o time= -p "$1" 2>/dev/null | awk -F'[:.]' '{ if (NF==3) print ($1*60+$2)*1000+$3*10; else if (NF==4) print (($1*60+$2)*60+$3)*1000+$4*10; else print "" }'
}

# Prints the last lines of the app log, for a failed run.
show_log() {
  tail -n 20 "$DATA/app.log" >&2 || true
}

EXIT_AFTER=$((WARMUP + WINDOW + 5))
VITALIS_DATA_DIR="$DATA" VITALIS_NO_LOGIN_ITEM=1 "$BIN" --exit-after "$EXIT_AFTER" >"$DATA/app.log" 2>&1 &
PID=$!
LAUNCHED=$(date +%s)

sleep "$WARMUP"
T0=$(cpu_ms "$PID")
S0=$(date +%s)
if [ -z "$T0" ]; then
  show_log
  fail "the app exited early"
fi

sleep "$WINDOW"
T1=$(cpu_ms "$PID")
S1=$(date +%s)
ELAPSED=$((S1 - S0))
[ "$ELAPSED" -gt 0 ] || ELAPSED=$WINDOW
if [ -z "$T1" ]; then
  show_log
  fail "the app exited early"
fi

STAT=$(ps -o stat= -p "$PID" 2>/dev/null | tr -d ' ')
case $STAT in
  ''|Z*) show_log; fail "the app exited early" ;;
esac

# Returns 1 when the app is gone or a zombie, and 0 while it runs.
running() {
  s=$(ps -o stat= -p "$PID" 2>/dev/null | tr -d ' ')
  case $s in
    ''|Z*) return 1 ;;
    *) return 0 ;;
  esac
}

# Waits for the app to exit by itself: it stops at --exit-after, so the limit adds 30 s of slack.
NOW=$(date +%s)
LIMIT=$((WARMUP + WINDOW + 5 + 30 - (NOW - LAUNCHED)))
i=0
while running; do
  if [ "$i" -ge "$LIMIT" ]; then
    show_log
    fail "the app did not exit by itself"
  fi
  sleep 1
  i=$((i + 1))
done

if ! wait "$PID"; then
  show_log
  fail "the app did not exit with status 0 (its log tail is above)"
fi

# Confirms only that the core read the seeded file and kept update_interval_s.
# The other seeded items are not checked.
KEPT=$(plutil -extract update_interval_s raw -o - "$DATA/settings.json" 2>/dev/null || echo "")
if [ "$KEPT" != "$INTERVAL" ]; then
  fail "the core did not keep the seeded update_interval_s ('$KEPT' instead of '$INTERVAL')"
fi

MS=$((T1 - T0))
PERCENT=$(awk -v ms="$MS" -v e="$ELAPSED" 'BEGIN { printf "%.2f", ms / (e * 1000) * 100 }')

# Machine and app details are read after the measured window, so they do not disturb it.
STAMP=$(date '+%Y-%m-%d %H:%M %z')
MODEL=$(sysctl -n hw.model 2>/dev/null || echo unknown)
BRAND=$(sysctl -n machdep.cpu.brand_string 2>/dev/null || echo unknown)
MACOS=$(sw_vers -productVersion 2>/dev/null || echo unknown)
DISPLAYS=$(system_profiler SPDisplaysDataType 2>/dev/null | grep -c 'Online: Yes' || true)
VERSION=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist" 2>/dev/null || echo unknown)

REPORT="$DATA/report.md"
{
  printf '%s\n' "## Menu bar CPU run, $STAMP"
  printf '\n'
  printf '%s\n' "- Machine: $MODEL, $BRAND, macOS $MACOS"
  printf '%s\n' "- Displays online: $DISPLAYS"
  printf '%s\n' "- App: $APP, version $VERSION"
  printf '%s\n' "- Settings: update_interval_s $INTERVAL; seven visible indicators (the two network ones share one item): cpu chart, gpu bars, mem ring, disk:0 ring, net.down and net.up chart, tmp text; latency off; no popover open"
  printf '%s\n' "- Window: ${WARMUP} s warm-up, ${WINDOW} s measured"
  printf '%s\n' "- Elapsed: ${ELAPSED} s (ps TIME has a 10 ms resolution, so a 20 s window carries about 0.1 percentage point of error)"
  printf '%s\n' "- CPU time in the window: ${MS} ms"
  printf '%s\n' "- Average: ${PERCENT}% of one core"
} >"$REPORT"

cat "$REPORT"
if [ -n "$OUTPUT" ]; then
  mkdir -p "$(dirname "$OUTPUT")"
  cp "$REPORT" "$OUTPUT"
fi

if [ -n "$MAX" ] && awk -v p="$PERCENT" -v m="$MAX" 'BEGIN { exit !(p > m) }'; then
  fail "average ${PERCENT}% is above the limit of ${MAX}%"
fi
exit 0
