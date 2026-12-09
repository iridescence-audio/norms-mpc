#!/bin/sh
# Compile the engines' SynthDefs (engines/<Engine>.scd, copied from each engine's .sc) with sclang into
# compiled/<Engine>/<def>.scsyndef. The compiled files are kept in the repository, so building the runtime needs no
# SuperCollider; run this again only when an engine's .scd changes. Then: scsyndef.py --header ../../src/nornsrt/sc_synthdefs.h
# usage: compile.sh [Engine ...]      (default: every engines/*.scd)   SCLANG=<path> overrides the sclang location
set -eu
cd "$(dirname "$0")"
SCLANG="${SCLANG:-/Applications/SuperCollider.app/Contents/MacOS/sclang}"
[ $# -gt 0 ] || set -- $(cd engines && ls *.scd | sed 's/\.scd$//')
for e in "$@"; do
  rm -rf "compiled/$e"; mkdir -p "compiled/$e"
  log=$(mktemp)
  "$SCLANG" "engines/$e.scd" "$PWD/compiled/$e/" > "$log" 2>&1 &
  pid=$!
  i=0; while kill -0 $pid 2>/dev/null && [ $i -lt 120 ]; do sleep 1; i=$((i+1)); done
  kill $pid 2>/dev/null || true
  if grep -q "ERROR" "$log" || [ -z "$(ls "compiled/$e")" ]; then cat "$log"; echo "compile.sh: $e failed"; exit 1; fi
  rm -f "$log"
  echo "$e: $(cd "compiled/$e" && ls | tr '\n' ' ')"
done
