#!/bin/sh
# Run every patch (a folder with main.pd) under a directory through orgrt-cli (on a copy); one log per patch and a summary.
# usage: catalogue.sh <patches dir> <out dir> [seconds]
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
SRC=$1; OUT=$2; SECS=${3:-6}
mkdir -p "$OUT/logs"
# patches write into their own folders (recordings, sequences, knobs.txt): run a copy
rm -rf "$OUT/work"; cp -R "$SRC" "$OUT/work"; SRC="$OUT/work"
CLI="$HERE/out/orgrt-cli"; M="$HERE/out/mother"
find "$SRC" -name main.pd -print | while IFS= read -r f; do dirname "$f"; done | sort > "$OUT/patches.txt"
export SRC OUT SECS CLI M
tr '\n' '\0' < "$OUT/patches.txt" | xargs -0 -P 8 -I{} sh -c '
  d="$1"; rel=${d#"$SRC"/}; key=$(printf "%s" "$rel" | tr "/ " "__")
  ( cd "$d" && perl -e "alarm shift; exec @ARGV" 120 "$CLI" "$M" "$d" "$SECS" ) > "$OUT/logs/$key.log" 2>&1 || echo "result CRASH-or-timeout" >> "$OUT/logs/$key.log"
' _ {}
: > "$OUT/summary.txt"
while IFS= read -r d; do
  rel=${d#"$SRC"/}; key=$(printf '%s' "$rel" | tr '/ ' '__')
  r=$(grep '^result' "$OUT/logs/$key.log" | tail -n 1)
  missing=$(grep -B1 "couldn't create" "$OUT/logs/$key.log" | grep -v "couldn't create" | grep -v '^--' | sed -E 's/^organelle: pd: //; s/^verbose\([0-9]\): //; s/^error: //' | awk '{print $1}' | sort -u | tr '\n' ' ')
  # hard errors: anything but a data file the patch makes itself later (recordings, sequences, slots, knobs.txt)
  hard=$(grep "^organelle: pd: error" "$OUT/logs/$key.log" | grep -vcE "can't open|read failed|No such file|unable to open|write failed|nothing found for" || true)
  printf '%s\t%s\tmissing: %s\thard: %s\n' "$rel" "$r" "$missing" "$hard" >> "$OUT/summary.txt"
done < "$OUT/patches.txt"
echo "$(wc -l < "$OUT/patches.txt") patches; $(grep -c 'errors 0 ' "$OUT/summary.txt" || true) with no errors, $(grep -c 'hard: 0$' "$OUT/summary.txt" || true) with no hard errors"
