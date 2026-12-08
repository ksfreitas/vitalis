#!/bin/sh
# Checks every .strings table of the macOS shell in the two languages (Localizable.strings, Panels.strings, ...):
# a table must exist in both languages, the key sets must be equal, no key may be duplicated, no value may be
# empty, and a key must use the same format placeholders in both files.
# Usage: tools/tests/test-strings-parity.sh [strings-directory]
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
DIR=${1:-"$ROOT/native/macos/Vitalis"}

fail() {
  printf 'test-strings-parity: %s\n' "$1" >&2
  exit 1
}

# The tables of both languages: a table that exists in one language only is an error.
TABLES=$(for dir in "$DIR/pt-BR.lproj" "$DIR/en-US.lproj"; do
  [ -d "$dir" ] || fail "missing $dir"
  for file in "$dir"/*.strings; do
    [ -f "$file" ] && basename "$file"
  done
done | sort -u)
[ -n "$TABLES" ] || fail "no .strings table found in $DIR"
for table in $TABLES; do
  [ -f "$DIR/pt-BR.lproj/$table" ] || fail "$table exists in en-US only: missing $DIR/pt-BR.lproj/$table"
  [ -f "$DIR/en-US.lproj/$table" ] || fail "$table exists in pt-BR only: missing $DIR/en-US.lproj/$table"
done

TMP=$(mktemp -d "${TMPDIR:-/tmp}/vitalis-strings.XXXXXX")
trap 'rm -rf "$TMP"' EXIT INT TERM

# One line per entry: key<TAB>value. Comment-only lines and blank lines are skipped. An entry that does
# not match the `"key" = "value";` shape is an error, so a typo cannot hide a key.
extract() {
  awk '
    /^[[:space:]]*$/ { next }
    /^[[:space:]]*\/\*.*\*\/[[:space:]]*$/ { next }
    /^[[:space:]]*"([^"\\]|\\.)*"[[:space:]]*=[[:space:]]*"([^"\\]|\\.)*"[[:space:]]*;[[:space:]]*$/ {
      line = $0
      sub(/^[[:space:]]*"/, "", line)
      key = line
      sub(/"[[:space:]]*=.*$/, "", key)
      value = line
      sub(/^([^"\\]|\\.)*"[[:space:]]*=[[:space:]]*"/, "", value)
      sub(/"[[:space:]]*;[[:space:]]*$/, "", value)
      printf "%s\t%s\n", key, value
      next
    }
    { printf "MALFORMED\t%d: %s\n", NR, $0 }
  ' "$1"
}

status=0
total=0

# Checks one table: its name is a file name such as Localizable.strings.
check_table() {
  table=$1
  PT="$DIR/pt-BR.lproj/$table"
  EN="$DIR/en-US.lproj/$table"
  extract "$PT" > "$TMP/pt.tsv"
  extract "$EN" > "$TMP/en.tsv"

  for pair in "pt-BR:$TMP/pt.tsv" "en-US:$TMP/en.tsv"; do
    name=${pair%%:*}
    file=${pair#*:}
    if grep -q '^MALFORMED' "$file"; then
      awk -F '\t' -v name="$name" '$1 == "MALFORMED" { printf "%s: malformed line %s\n", name, $2 }' "$file" >&2
      status=1
    fi
    empty=$(awk -F '\t' '$1 != "MALFORMED" && $2 == "" { print $1 }' "$file")
    if [ -n "$empty" ]; then
      printf '%s %s: empty value for key(s):\n%s\n' "$table" "$name" "$empty" >&2
      status=1
    fi
    dups=$(awk -F '\t' '$1 != "MALFORMED" { print $1 }' "$file" | sort | uniq -d)
    if [ -n "$dups" ]; then
      printf '%s: duplicated key(s):\n%s\n' "$name" "$dups" >&2
      status=1
    fi
    awk -F '\t' '$1 != "MALFORMED" { print $1 }' "$file" | sort -u > "$file.keys"
  done

  if ! diff "$TMP/pt.tsv.keys" "$TMP/en.tsv.keys" > "$TMP/keys.diff"; then
    printf '%s: key sets differ (< pt-BR only, > en-US only):\n' "$table" >&2
    grep '^[<>]' "$TMP/keys.diff" >&2
    status=1
  fi

  # The placeholders (%@, %1$@, %d, ...) of each key must be the same in both languages.
  placeholders() {
    awk -F '\t' '
      $1 != "MALFORMED" {
        value = $2
        list = ""
        while (match(value, /%[0-9]*\$?[@dsfu]/)) {
          list = list substr(value, RSTART, RLENGTH) " "
          value = substr(value, RSTART + RLENGTH)
        }
        printf "%s\t%s\n", $1, list
      }
    ' "$1" | sort
  }
  placeholders "$TMP/pt.tsv" > "$TMP/pt.ph"
  placeholders "$TMP/en.tsv" > "$TMP/en.ph"
  if ! diff "$TMP/pt.ph" "$TMP/en.ph" > "$TMP/ph.diff"; then
    printf '%s: format placeholders differ:\n' "$table" >&2
    grep '^[<>]' "$TMP/ph.diff" >&2
    status=1
  fi
  count=$(wc -l < "$TMP/pt.tsv" | tr -d ' ')
  total=$((total + count))
  printf 'test-strings-parity: %s: %s keys in both languages\n' "$table" "$count"
}

for table in $TABLES; do
  check_table "$table"
done

if [ "$status" -ne 0 ]; then
  exit 1
fi
printf 'test-strings-parity: ok (%s keys in both languages)\n' "$total"
