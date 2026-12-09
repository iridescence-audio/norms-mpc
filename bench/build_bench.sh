#!/bin/sh
# Build softcut_bench against the pinned, unmodified softcut-lib in upstream/softcut-lib.
#   bench/build_bench.sh host   -> $OUT/softcut_bench-host   (clang, -O2)
#   bench/build_bench.sh arm    -> $OUT/softcut_bench-arm32  (SDK zig, armv7 hard-float, glibc 2.31, Cortex-A17)
# OUT defaults to a temporary directory without spaces (zig breaks on spaces in object paths, see
# MPC-PLATFORM-HANDBOOK.md section 3).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
SC="$ROOT/upstream/softcut-lib/softcut-lib"
OUT=${OUT:-$(mktemp -d /tmp/scbench.XXXXXX)}
WORK=$(mktemp -d /tmp/scbsrc.XXXXXX)
# copy sources to a space-free path (the project folder name contains a space)
mkdir -p "$WORK/src" "$WORK/include"
for f in Voice ReadWriteHead SubHead FadeCurves Svf; do cp "$SC/src/$f.cpp" "$WORK/src/"; done
cp -R "$SC/include/softcut" "$WORK/include/"
cp "$HERE/softcut_bench.cpp" "$WORK/"
FLAGS="-std=c++17 -O2 -ffp-contract=off -DNDEBUG -I$WORK/include"
case "${1:-host}" in
  host)
    clang++ $FLAGS "$WORK"/src/*.cpp "$WORK/softcut_bench.cpp" -o "$OUT/softcut_bench-host"
    echo "$OUT/softcut_bench-host" ;;
  arm)
    ZIGPY=${ZIGPY:-"$ROOT/.cache/zigenv/bin/python"}
    "$ZIGPY" -m ziglang c++ -target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 $FLAGS \
      "$WORK"/src/*.cpp "$WORK/softcut_bench.cpp" -o "$OUT/softcut_bench-arm32"
    file "$OUT/softcut_bench-arm32" || true
    echo "$OUT/softcut_bench-arm32" ;;
  *) echo "usage: $0 host|arm" >&2; exit 2 ;;
esac
