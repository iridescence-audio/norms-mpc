#!/bin/sh
# ARM (Live II) build of orgrt-cli for benchmarks from /tmp on the device. Prints the binary's path.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd)
ZIGPY=${ZIGPY:-"$ROOT/.cache/zigenv/bin/python"}
LIB="$ROOT/src/pdlib/out/libpd-arm32.a"
[ -f "$LIB" ] || (cd "$ROOT/src/pdlib" && TARGET=arm32 OUT=out/libpd-arm32.a ./build.sh > /dev/null)
OUT=${OUT:-"$HERE/out"}; mkdir -p "$OUT"
W=$(mktemp -d "${TMPDIR:-/tmp}/orgcli.XXXXXX")   # the repository path has a space: compile through links
ln -s "$HERE" "$W/o"; ln -s "$ROOT/upstream/organelle/libpd" "$W/p"; ln -s "$LIB" "$W/libpd.a"
"$ZIGPY" -m ziglang c++ -target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 -std=c++17 -O2 -ffp-contract=off -w \
  -DPDINSTANCE -DPDTHREADS -I"$W/o" -I"$W/o/oled" -I"$W/p/libpd_wrapper" -I"$W/p/pure-data/src" \
  "$W/o/orgrt.cpp" "$W/o/cli.cpp" "$W/o/oled/OledScreen.cpp" "$W/libpd.a" -o "$W/orgrt-cli-arm32"
cp "$W/orgrt-cli-arm32" "$OUT/orgrt-cli-arm32"
echo "$OUT/orgrt-cli-arm32"
