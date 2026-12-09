#!/bin/sh
# Cross-build nornsrt-cli for the MPC Live II (armv7 hard-float, glibc 2.31, Cortex-A17) with the SDK zig.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd)
ZIGPY=${ZIGPY:-"$ROOT/.cache/zigenv/bin/python"}
zcc() { "$ZIGPY" -m ziglang cc -target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 "$@"; }
zcxx() { "$ZIGPY" -m ziglang c++ -target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 "$@"; }
W=$(mktemp -d "${TMPDIR:-/tmp}/nrtarm.XXXXXX"); mkdir -p "$W/lua" "$W/sc" "$W/q"
cp "$ROOT"/poc/third_party/lua-5.3.6/src/*.c "$ROOT"/poc/third_party/lua-5.3.6/src/*.h "$W/lua/"; rm -f "$W/lua/lua.c" "$W/lua/luac.c"
cp "$ROOT"/src/nornsrt/third_party/lua-cjson/*.c "$ROOT"/src/nornsrt/third_party/lua-cjson/*.h "$W/lua/"   # cjson, built with Lua
cp -R "$ROOT/src/softcut-lib/include" "$ROOT/src/softcut-lib/src" "$W/sc/"
cp "$ROOT/poc/third_party/concurrentqueue/concurrentqueue.h" "$W/q/"; cp -R "$ROOT/src/cutd" "$W/cutd"; cp -R "$ROOT/src/nornsrt" "$W/nornsrt"; cp -R "$ROOT/src/companion" "$W/companion"
# SCH=<arm libsch.a from TARGET=arm src/scsynth/build.sh>: embed scsynth (the SuperCollider engines)
SCFLAGS=""; SCLIBS=""
if [ -n "${SCH:-}" ]; then cp -R "$ROOT/src/scsynth" "$W/scsynth"; SCFLAGS="-DNORNSRT_SC -Iscsynth"; SCLIBS="$SCH -ldl"; fi
cd "$W"
for f in lua/*.c; do zcc -c -O2 -Ilua -DLUA_USE_POSIX -DLUA_COMPAT_5_2 -w "$f" -o "${f%.c}.o"; done
zcxx -std=c++20 -O2 -ffp-contract=off -DLUA_COMPAT_5_2 -w $SCFLAGS -Ilua -Icutd -Icutd/crone -Isc/include -Iq -Inornsrt -Icompanion \
  nornsrt/runtime.cpp nornsrt/sc_engines.cpp nornsrt/screen.cpp nornsrt/cli.cpp companion/companion.cpp companion/page.cpp cutd/crone/SoftcutClient.cpp cutd/crone/BufDiskWorker.cpp cutd/crone/Window.cpp cutd/drwav_impl.cpp cutd/commands.cpp \
  sc/src/*.cpp lua/*.o $SCLIBS -lpthread -o nornsrt-cli-arm32
mkdir -p "$ROOT/poc/device-bench/bin" && cp nornsrt-cli-arm32 "$ROOT/poc/device-bench/bin/"
shasum -a 256 "$ROOT/poc/device-bench/bin/nornsrt-cli-arm32"
