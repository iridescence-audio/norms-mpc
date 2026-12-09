#!/bin/sh
# Desktop build of the Organelle runtime CLI (tests and the patch catalogue run). Prints the binary's path.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd)
LIB="$ROOT/src/pdlib/out/libpd-desktop.a"
[ -f "$LIB" ] || (cd "$ROOT/src/pdlib" && OUT=out/libpd-desktop.a ./build.sh > /dev/null)
OUT=${OUT:-"$HERE/out"}; mkdir -p "$OUT"
P="$ROOT/upstream/organelle/libpd"
clang++ -std=c++17 -O2 -g -DPDINSTANCE -DPDTHREADS -I"$HERE" -I"$HERE/oled" -I"$P/libpd_wrapper" -I"$P/pure-data/src" \
  "$HERE/orgrt.cpp" "$HERE/cli.cpp" "$HERE/oled/OledScreen.cpp" "$LIB" -o "$OUT/orgrt-cli" -w
python3 "$HERE/mother/make_mother.py" "$ROOT/upstream/organelle/Organelle_OS" "$OUT/mother" > /dev/null
# Pd's own abstractions from extra/ (rev1~, rev2~, rev3~, hilbert~, ...): searched by every patch
mkdir -p "$OUT/lib"; for f in "$P"/pure-data/extra/*.pd; do case "$f" in *-help.pd) ;; *) cp "$f" "$OUT/lib/" ;; esac; done
echo "$OUT/orgrt-cli"
