#!/bin/sh
# Build the norns plugin in a space-free SDK copy. Stages flat into src/: the plugin, nornsrt, cutd, crone headers,
# softcut-lib, concurrentqueue, dr_wav and Lua 5.3.6 (compiled as C++: the SDK compiles only .cpp). Content/home gets
# the norns lua tree and the test scripts. Every compiled file gets '#pragma clang fp contract(off)'.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
W=$(mktemp -d "${TMPDIR:-/tmp}/nrnsplug.XXXXXX")
. "$HERE/../sdk_env.sh"   # EDITION (public: norms | personal), the SDK copy in $W/sdk, FOLDER, SLUG
P="$W/sdk/plugins/norns"; mkdir -p "$P/src/third_party" "$P/Content/home/dust/code" "$P/Content/home/dust/data" "$P/Content/home/dust/audio/tape" "$P/Content/home/norns"
cp "$MANIFEST" "$P/plugin.json"
if [ "$EDITION" = public ]; then
  sed 's/"name": "NORNS"/"name": "NORMS"/' "$HERE/ui.json" > "$P/ui.json"; readme_public "$P/README.md"
  # GET MORE: the scripts norms can download from their authors (pinned; tools/gen-get-more.py makes the list)
  mkdir -p "$P/Content/getmore"; cp "$HERE/getmore/get-more.sh" "$HERE/getmore/get-more.tsv" "$P/Content/getmore/"
else
  cp "$HERE/ui.json" "$HERE/README.md" "$P/"
fi
cp "$HERE/nornsrt-buffers.txt" "$P/Content/home/"
cp "$HERE/nornsrt-core.txt" "$P/Content/home/"
S="$ROOT/src/softcut-lib"; L="$ROOT/poc/third_party/lua-5.3.6/src"
cp -R "$S/include/softcut" "$P/src/softcut"
cp "$ROOT"/src/cutd/crone/*.h "$ROOT/src/cutd/spsc_ring.h" "$ROOT/src/cutd/cutd.h" "$ROOT/src/cutd/sndfile_drwav.h" "$ROOT/poc/third_party/concurrentqueue/concurrentqueue.h" "$P/src/"
cp "$ROOT/src/cutd/third_party/dr_wav.h" "$ROOT/src/nornsrt/third_party/stb_truetype.h" "$P/src/third_party/"
cp "$ROOT"/src/nornsrt/*.h "$ROOT"/src/companion/*.h "$ROOT"/src/alsamidi/*.h "$ROOT"/src/overlay/*.h "$L"/*.h "$P/src/"
# SuperCollider engines (src/scsynth): the ARM builds link the prebuilt scsynth libraries; the native test build stays
# without (scsynth is tested through nornsrt-cli). Build them once: TARGET=arm32|arm64 OUT=... src/scsynth/build.sh
cp "$ROOT/src/scsynth/sch.h" "$P/src/"
SCO="$ROOT/src/scsynth/out"
for t in arm32 arm64; do
  [ -f "$SCO/libsch-$t.a" ] || (cd "$ROOT/src/scsynth" && TARGET=$t OUT="$SCO/libsch-$t.a" ./build.sh > /dev/null)
done
ln -s "$SCO/libsch-arm32.a" "$W/libsch-arm32.a"; ln -s "$SCO/libsch-arm64.a" "$W/libsch-arm64.a"
export NORNS_SCH_ARM32="$W/libsch-arm32.a" NORNS_SCH_ARM64="$W/libsch-arm64.a"
python3 - "$W/sdk/tools/build.py" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
a = "        flags = self.common_flags() + self.link_flags_arm()\n"
assert a in s
s = s.replace(a, a + "        _sch = os.environ.get('NORNS_SCH_' + target.upper())   # norns: scsynth engines\n"
                     "        if _sch: flags = flags + ['-DNORNSRT_SC']\n", 1)
b = '["-target", zig_target, "-mcpu=" + zig_cpu, "-o", output] + self.sources'
assert b in s
s = s.replace(b, b + " + ([_sch, '-ldl'] if _sch else [])", 1)
open(p, 'w').write(s)
PY
pragma() { { echo '#pragma clang fp contract(off)'; cat "$1"; } > "$2"; }
for f in "$HERE"/src/*.cpp "$ROOT/src/nornsrt/runtime.cpp" "$ROOT/src/nornsrt/sc_engines.cpp" "$ROOT/src/nornsrt/screen.cpp" "$ROOT/src/companion/companion.cpp" "$ROOT/src/companion/page.cpp" "$ROOT/src/alsamidi/alsa_midi.cpp" "$ROOT/src/overlay/overlay.cpp" "$ROOT/src/cutd/crone/SoftcutClient.cpp" "$ROOT/src/cutd/crone/BufDiskWorker.cpp" "$ROOT/src/cutd/crone/Window.cpp" \
         "$ROOT/src/cutd/drwav_impl.cpp" "$ROOT/src/cutd/commands.cpp" "$S"/src/*.cpp; do pragma "$f" "$P/src/$(basename "$f")"; done
for f in "$L"/*.c; do b=$(basename "$f" .c); [ "$b" = lua ] || [ "$b" = luac ] && continue; cp "$f" "$P/src/lua_$b.cpp"; done
C="$ROOT/src/nornsrt/third_party/lua-cjson"   # lua-cjson (MIT), as C++ like Lua
for f in "$C"/*.c; do cp "$f" "$P/src/cjson_$(basename "$f" .c).cpp"; done
cp "$C"/*.h "$P/src/"
# norns home: the norns lua tree (no tests) and the bundled scripts (public: bundle-public.txt; personal: the owner's
# test set, for use on the owner's device only)
rsync -a --exclude test "$ROOT/upstream/norns/lua" "$P/Content/home/norns/"
# norns TrueType faces with a known licence, plus their notices: norns.ttf (norns repo, GPL-3.0), Roboto (Apache-2.0),
# Vera (Bitstream Vera). basis33, liquid and Particle carry no licence notice and are not shipped; scripts asking for
# them get norns.ttf (Screen falls back). The BDF faces in resources/bmp are not used yet.
R="$ROOT/upstream/norns/resources"; mkdir -p "$P/Content/home/norns/resources"
cp "$R/norns.ttf" "$R"/Roboto-*.ttf "$R"/Vera*.ttf "$R"/*LICENSE* "$P/Content/home/norns/resources/"
if [ "$EDITION" = public ]; then
# public: only scripts with an open-source licence, each with its LICENSE (bundle-public.txt; pins in upstream.lock)
grep -v '^#' "$HERE/bundle-public.txt" | while read -r kind name _; do
  [ -n "$kind" ] || continue
  [ "$kind" = drop ] && continue
  case "$kind" in cat) src="$ROOT/upstream/catalog/$name";; full) src="$ROOT/upstream/full/$name";; scripts) src="$ROOT/upstream/scripts/$name";;
    *) echo "bundle-public.txt: unknown kind $kind" >&2; exit 1;; esac
  [ -d "$src" ] || { echo "missing ${src#$ROOT/} (run tools/upstream/fetch.sh)" >&2; exit 1; }
  dst="$P/Content/home/dust/code/${name#*__}"
  rsync -a --exclude .git --exclude .github --exclude .DS_Store --exclude tests/ --exclude /docs/ --exclude /images/ \
    --exclude .rev.txt --exclude .tree.txt "$src/" "$dst/"
  ls "$dst" | grep -q -i -E '^(licen[cs]e|copying)' || { echo "$name: no licence file in the bundle" >&2; exit 1; }
  # our changes to a bundled script (patches/<folder>.diff, explained in patches/<folder>.txt, copied as NORMS.txt)
  if [ -f "$HERE/patches/${name#*__}.diff" ]; then
    patch -s -p1 -d "$dst" < "$HERE/patches/${name#*__}.diff" || { echo "${name#*__}: patch failed" >&2; exit 1; }
    cp "$HERE/patches/${name#*__}.txt" "$dst/NORMS.txt"
  fi
done || exit 1
# files left out of bundled scripts ("drop <folder>/<path>" in bundle-public.txt): other people's recordings and the like
grep '^drop ' "$HERE/bundle-public.txt" | while read -r _ f _; do
  [ -e "$P/Content/home/dust/code/$f" ] || { echo "drop $f: not in the bundle" >&2; exit 1; }
  rm -rf "$P/Content/home/dust/code/$f"
done || exit 1
else
for s in cranes oooooo barcode reels tunnels mlre; do rsync -a --exclude .git "$ROOT/upstream/scripts/$s" "$P/Content/home/dust/code/"; done
rsync -a --exclude .git --exclude '*.png' "$ROOT/upstream/softcut-studies" "$P/Content/home/dust/code/"
# norns-community scripts that run cleanly in nornsrt (bundle-catalog.txt), from the Lua-only catalogue clones
grep -v '^#' "$HERE/bundle-catalog.txt" | grep -v '^!' | while read -r repo; do
  [ -n "$repo" ] || continue
  rsync -a --exclude .git --exclude .rev.txt --exclude .tree.txt "$ROOT/upstream/catalog/$repo/" "$P/Content/home/dust/code/${repo#*__}/"
done
# projects that need their whole repository (libraries as submodules, audio, presets): bundle-full.txt, full clones
grep -v '^#' "$HERE/bundle-full.txt" | while read -r a b; do
  repo=${b:-$a}; [ -n "$repo" ] || continue
  [ -d "$ROOT/upstream/full/$repo" ] || { echo "missing upstream/full/$repo (see SETUP.md)" >&2; exit 1; }
  rsync -a --exclude .git --exclude .github --exclude .DS_Store --exclude tests/ --exclude /docs/ --exclude /images/ \
    "$ROOT/upstream/full/$repo/" "$P/Content/home/dust/code/${repo#*__}/"
done || exit 1
fi
grep '^!' "$HERE/bundle-catalog.txt" | sed 's/^!//' | while read -r f; do
  repo=${f%%/*}; rm -f "$P/Content/home/dust/code/${repo#*__}/${f#*/}"
done
# curated help, for the bundled scripts only ('/' in names as '_')
mkdir -p "$P/Content/home/nornsrt-help"
for h in "$HERE"/help/*.txt; do b=$(basename "$h" .txt); [ -d "$P/Content/home/dust/code/${b%%_*}" ] && cp "$h" "$P/Content/home/nornsrt-help/"; done
if [ "$EDITION" = public ]; then licence_public "$P"; fi
cd "$W/sdk" && python3 tools/build.py plugins/norns $EDITION_DEFINE --define LUA_COMPAT_5_2=1 --define LUA_USE_POSIX=1 --define NORNSRT_LUA_CPP=1 ${BUILD_ARGS:-}
# on/off parameters whose value text is a status ("starting", "off (3 ports)") are dumped as 2-way choices, which
# gen_ui draws as two segment buttons; mark them bool again and regenerate, so they get the pill toggle (which still
# shows the status text next to it)
python3 - plugins/norns/build/params.json <<'PY'
import json, sys
p = sys.argv[1]; d = json.load(open(p))
for q in d["params"]:
    if q["name"] in ("Screen", "MIDI"):
        q["kind"] = "bool"; q["choices"] = ["Off", "On"]
json.dump(d, open(p, "w"), indent=2)
PY
python3 tools/gen_ui.py --params plugins/norns/build/params.json --ui plugins/norns/ui.json --kit-cache plugins/norns/build \
  --out "plugins/norns/build/$FOLDER/Plugin Skins" | tail -n 1
python3 "$HERE/skin_post.py" "plugins/norns/build/$FOLDER/Plugin Skins"   # row Q-Link banks + SURFACE page
.sdk-tools/host_sim plugins/norns/build/native/$SLUG.dylib test --seconds 3 --wav "$HERE/host_sim.wav" | tail -n 8
# the native host_sim run may write into the build tree's Content (version.txt, dust/data): never ship that
find plugins/norns/build -path '*Content/home/version.txt' -delete; find plugins/norns/build -path '*Content/home/dust/data/*' -mindepth 1 -prune -exec rm -rf {} + 2>/dev/null || true
python3 tools/package.py plugins/norns | tail -n 3
sdk_save_cache
sdk_copy_out plugins/norns
