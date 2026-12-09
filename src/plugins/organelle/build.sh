#!/bin/sh
# Build the Organelle plugin in a space-free SDK copy (the repository path has a space).
# Stages flat into src/: the plugin, the runtime (src/organelle), C&G's OledScreen, the surface (src/orgsurface), the
# companion page and ALSA MIDI (shared with the norns plugin, unchanged), Pd's headers. libpd (src/pdlib) is linked
# into every target through a patched copy of the SDK's build.py. Content: mother.pd (made from C&G's), Pd's extra
# abstractions, the 108 official patches without their binary externals, and organelle-core.txt (the patches that
# run without Pd errors on the desktop, from src/organelle/tools/catalogue.sh).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
O="$ROOT/src/organelle"; U="$ROOT/upstream/organelle"
W=$(mktemp -d "${TMPDIR:-/tmp}/orgplug.XXXXXX")
. "$HERE/../sdk_env.sh"   # EDITION (public: Pd Patch Host | personal), the SDK copy in $W/sdk, FOLDER, SLUG
# libpd for each target (rebuilt each time: 10 s each, and never stale)
for t in desktop arm32 arm64; do (cd "$ROOT/src/pdlib" && TARGET=$t OUT="out/libpd-$t.a" ./build.sh > /dev/null); done
for t in desktop arm32 arm64; do ln -s "$ROOT/src/pdlib/out/libpd-$t.a" "$W/libpd-$t.a"; done
export ORG_PD_NATIVE="$W/libpd-desktop.a" ORG_PD_ARM32="$W/libpd-arm32.a" ORG_PD_ARM64="$W/libpd-arm64.a"
python3 - "$W/sdk/tools/build.py" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
a = '["-target", zig_target, "-mcpu=" + zig_cpu, "-o", output] + self.sources'
assert a in s
s = s.replace(a, a + " + [os.environ['ORG_PD_' + target.upper()]]", 1)
b = 'argv = self.zig + ["c++"] + flags + native_target_flags_for_zig() + ["-o", output] + self.sources'
assert b in s
s = s.replace(b, b + " + [os.environ['ORG_PD_NATIVE']]", 1)
open(p, 'w').write(s)
PY
P="$W/sdk/plugins/organelle"; mkdir -p "$P/src" "$P/Content"
cp "$MANIFEST" "$P/plugin.json"
if [ "$EDITION" = public ]; then
  sed 's/"name": "ORGANELLE"/"name": "PATCH"/' "$HERE/ui.json" > "$P/ui.json"; readme_public "$P/README.md"
else
  cp "$HERE/ui.json" "$HERE/README.md" "$P/"
fi
pragma() { { echo '#pragma clang fp contract(off)'; cat "$1"; } > "$2"; }
for f in "$HERE/src/Organelle.cpp" "$O/orgrt.cpp" "$O/oled/OledScreen.cpp" "$ROOT/src/orgsurface/orgsurface.cpp" \
         "$ROOT/src/companion/companion.cpp" "$ROOT/src/companion/page.cpp" "$ROOT/src/alsamidi/alsa_midi.cpp"; do
  pragma "$f" "$P/src/$(basename "$f")"
done
cp "$O/orgrt.h" "$O/oled/OledScreen.h" "$O/oled/fonts.h" "$ROOT/src/orgsurface/orgsurface.h" "$ROOT/src/companion/companion.h" \
   "$ROOT/src/alsamidi/alsa_midi.h" "$U/libpd/pure-data/src/m_pd.h" "$U/libpd/libpd_wrapper/z_libpd.h" "$P/src/"
# Content
python3 "$O/mother/make_mother.py" "$U/Organelle_OS" "$P/Content/mother" > /dev/null
mkdir -p "$P/Content/pdlib"
for f in "$U"/libpd/pure-data/extra/*.pd; do case "$f" in *-help.pd) ;; *) cp "$f" "$P/Content/pdlib/" ;; esac; done
rsync -a --exclude .git --exclude '*.pd_linux' --exclude '*.pd_darwin' --exclude '*.so' --exclude '*.o' --exclude '.DS_Store' \
  --exclude '/README.md' "$U/Organelle_Patches/" "$P/Content/patches/"
cp "$O/oled/LICENSE.organelle" "$P/Content/LICENSE.critterandguitari.txt"
cp "$U/libpd/LICENSE.txt" "$P/Content/LICENSE.libpd.txt"; cp "$U/libpd/pure-data/LICENSE.txt" "$P/Content/LICENSE.pure-data.txt"
if [ "$EDITION" = public ]; then licence_public "$P"; fi
if [ "$EDITION" = public ]; then   # only patches that carry a licence file (100 of the 108: BSD or GPL)
  find "$P/Content/patches" -name main.pd | while read -r m; do
    d=$(dirname "$m"); ls "$d" | grep -q -i -E '^(licen[cs]e|copying)' || rm -rf "$d"
  done
  echo "public patches: $(find "$P/Content/patches" -name main.pd | wc -l | tr -d ' ')"
fi
# the checked set: run every bundled patch on the desktop runtime
(cd "$O" && ./build_cli.sh > /dev/null)
CAT="$W/catalogue"
"$O/tools/catalogue.sh" "$P/Content/patches" "$CAT" 6 > /dev/null   # runs a copy: nothing written into what ships
{ echo "# patches that ran 6 s on the desktop runtime with sound and no hard Pd errors (catalogue.sh: missing data"
  echo "# files a patch creates itself, such as recordings or saved sequences, do not count)"
  awk -F'\t' '$4 == "hard: 0" { split($2, a, " "); for (i = 1; i < length(a); i++) if (a[i] == "rms" && a[i+1] + 0 > 0.0005) print $1 }' "$CAT/summary.txt"
} > "$P/Content/organelle-core.txt"
echo "checked patches: $(grep -vc '^#' "$P/Content/organelle-core.txt") of $(wc -l < "$CAT/patches.txt")"
cd "$W/sdk" && python3 tools/build.py plugins/organelle $EDITION_DEFINE --define PDINSTANCE=1 --define PDTHREADS=1 ${BUILD_ARGS:-}
python3 - plugins/organelle/build/params.json <<'PY'
import json, sys
p = sys.argv[1]; d = json.load(open(p))
for q in d["params"]:
    if q["name"] in ("Screen", "MIDI", "MPC Screen"):
        q["kind"] = "bool"; q["choices"] = ["Off", "On"]
json.dump(d, open(p, "w"), indent=2)
PY
F="plugins/organelle/build/$FOLDER"
python3 tools/gen_ui.py --params plugins/organelle/build/params.json --ui plugins/organelle/ui.json --kit-cache plugins/organelle/build \
  --out "$F/Plugin Skins" | tail -n 1
python3 "$HERE/skin_post.py" "$F/Plugin Skins"
.sdk-tools/host_sim plugins/organelle/build/native/$SLUG.dylib test --seconds 3 --wav "$HERE/host_sim.wav" | tail -n 8
find plugins/organelle/build -path '*Content/user' -prune -exec rm -rf {} + 2>/dev/null || true
python3 tools/package.py plugins/organelle | tail -n 3
sdk_save_cache
sdk_copy_out plugins/organelle
