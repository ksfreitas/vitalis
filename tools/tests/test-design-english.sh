#!/bin/sh
# SC-008: the row chart files of the design package are written in en-US. Looks in components/RowHoverGraph/* and
# api/components/RowHoverGraph.md for pt-BR markers (accented letters, whole words that are pt-BR and not en-US) and
# for numbers written with a decimal comma before a unit. Exits 1 and lists every hit.
# Usage: tools/tests/test-design-english.sh [design-package-directory]
set -eu

# Byte-wise matching: the patterns below are UTF-8 byte sequences, so the result does not depend on the locale.
LC_ALL=C
export LC_ALL

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
DIR=${1:-"$ROOT/design/vitalis-design-system"}

fail() {
  printf 'test-design-english: %s\n' "$1" >&2
  exit 2
}

[ -d "$DIR" ] || fail "missing $DIR"

# The files of the row chart. A missing file is an error: the check must not pass on an empty list.
FILES=""
for file in "$DIR"/components/RowHoverGraph/* "$DIR/api/components/RowHoverGraph.md"; do
  [ -f "$file" ] || fail "missing file $file"
  FILES="$FILES $file"
done

# Accented letters of pt-BR, lower and upper case, as whole UTF-8 sequences (c-cedilla, a and o with tilde, and the
# acute, circumflex and grave vowels).
ACCENTS=$(printf '\303\247|\303\243|\303\265|\303\251|\303\255|\303\263|\303\272|\303\242|\303\252|\303\264|\303\240|\303\207|\303\203|\303\225|\303\211|\303\215|\303\223|\303\232|\303\202|\303\212|\303\224|\303\200|\303\201')
# Whole words that are pt-BR and not en-US, written without accents (the accented forms are caught above).
WORDS='nao|voce|voces|painel|pico|dados|intervalo|janela|historico|grafico|minimo|maximo|desde|ultima|ultimo'
# A number with a decimal comma (one or two digits after it, so the en-US group "1,456 rpm" is not one) right before a
# unit, as in "12,4 Mbit/s", "53,5%" or "3,2 GHz". The degree sign is the
# UTF-8 sequence C2 B0. Commas of code (array items, CSS lists) are not followed by a unit and do not match.
DEGREE=$(printf '\302\260')
DECIMAL_COMMA="[0-9],[0-9]{1,2} ?(%|$DEGREE|ms|W|rpm|fps|[kMGT]?Hz|B|[KMGT]iB|[kMGT]?bit)([^A-Za-z]|\$)"

status=0
check() {
  # $1 = label, $2 = file, $3 = extra grep flags, $4 = pattern
  out=$(grep -n $3 -e "$4" "$2" | cut -c 1-160 || true)
  if [ -n "$out" ]; then
    printf '%s\n' "$out" | while IFS= read -r line; do
      printf 'test-design-english: %s in %s: %s\n' "$1" "${2#"$ROOT"/}" "$line" >&2
    done
    status=1
  fi
}

count=0
for file in $FILES; do
  count=$((count + 1))
  check "accented letter" "$file" "-E" "$ACCENTS"
  check "pt-BR word" "$file" "-E -i -w" "$WORDS"
  check "decimal comma" "$file" "-E" "$DECIMAL_COMMA"
done

if [ "$status" -ne 0 ]; then
  exit 1
fi
printf 'test-design-english: ok (%s files, no pt-BR marker, no decimal comma)\n' "$count"
