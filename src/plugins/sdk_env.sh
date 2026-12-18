# Sourced by the plugin build scripts (after HERE, ROOT and W are set). Sets up:
#   - the edition: EDITION=public (default; the open-mpc release, plugin.json) or EDITION=personal
#     (plugin.personal.json, only in the private repository). EDITION_DEFINE goes to tools/build.py, FOLDER is the
#     SDK's "<Manufacturer> - VST - <Name>" build folder, OUT the build/dist location (build-personal/, dist-personal/
#     for the personal edition, so the two never overwrite each other);
#   - a space-free copy of the pinned SDK in $W/sdk with a cached zig toolchain. ZENV (default .cache/zigenv) is the
#     SDK's zig environment; when it does not exist yet, the SDK downloads zig (about 50 MB) and sdk_save_cache keeps it.
SDK="$ROOT/upstream/mpc-plugin-builder-sdk"
[ -d "$SDK/tools" ] || { echo "missing $SDK: run tools/upstream/fetch.sh" >&2; exit 1; }
EDITION=${EDITION:-public}
case "$EDITION" in
  public)   MANIFEST="$HERE/plugin.json";          EDITION_DEFINE="--define EDITION_PUBLIC=1"; OUT_BUILD="$HERE/build";          OUT_DIST="$HERE/dist" ;;
  personal) MANIFEST="$HERE/plugin.personal.json"; EDITION_DEFINE="";                          OUT_BUILD="$HERE/build-personal"; OUT_DIST="$HERE/dist-personal" ;;
  *) echo "EDITION must be public or personal" >&2; exit 1 ;;
esac
[ -f "$MANIFEST" ] || { echo "$MANIFEST missing (the personal edition is not part of the public repository)" >&2; exit 1; }
FOLDER=$(python3 -c 'import json, sys; m = json.load(open(sys.argv[1])); print("%s - VST - %s" % (m["manufacturer"], m["name"]))' "$MANIFEST")
echo "edition: $EDITION ($FOLDER)"

cp -R "$SDK" "$W/sdk"
# ARM links fail on any symbol nothing defines (-z defs). A shared library may otherwise link with symbols missing, and
# the MPC then refuses to load it without a word in its log ("Attempting to load VST" and nothing after): that is how
# norms 0.19.4-0.20.0 and Pd Patch Host 0.1.3 shipped without libsch / libpd (issue #1).
python3 - "$W/sdk/tools/build.py" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
a = '        flags = ["-Wl,--gc-sections"]\n        if not self.args.debug:\n            flags.append("-Wl,-s")\n'
assert a in s, "SDK build.py: link_flags_arm changed"
s = s.replace(a, '        flags = ["-Wl,--gc-sections", "-Wl,-z,defs"]\n        if not self.args.debug:\n            flags.append("-Wl,-s")\n', 1)
open(p, 'w').write(s)
PY
rm -rf "$W/sdk/.sdk-tools"; mkdir -p "$W/sdk/.sdk-tools"
ZENV=${ZENV:-"$ROOT/.cache/zigenv"}
[ -d "$ZENV" ] && ln -s "$ZENV" "$W/sdk/.sdk-tools/zigenv"
SIM="$(dirname "$ZENV")/host_sim"; [ -e "$SIM" ] && ln -s "$SIM" "$W/sdk/.sdk-tools/host_sim"

sdk_save_cache() {   # keep a toolchain the SDK fetched or built during this build for the next one
  if [ ! -e "$ZENV" ] && [ -d "$W/sdk/.sdk-tools/zigenv" ] && [ ! -L "$W/sdk/.sdk-tools/zigenv" ]; then
    mkdir -p "$(dirname "$ZENV")"; cp -R "$W/sdk/.sdk-tools/zigenv" "$ZENV"
  fi
  if [ ! -e "$SIM" ] && [ -f "$W/sdk/.sdk-tools/host_sim" ] && [ ! -L "$W/sdk/.sdk-tools/host_sim" ]; then
    mkdir -p "$(dirname "$SIM")"; cp "$W/sdk/.sdk-tools/host_sim" "$SIM"
  fi
}

sdk_copy_out() {   # <sdk plugin dir>: the build tree and zip to OUT_BUILD / OUT_DIST
  rm -rf "$OUT_BUILD" "$OUT_DIST"; mkdir -p "$OUT_BUILD" "$OUT_DIST"
  cp -R "$1/build/." "$OUT_BUILD/"; cp "$1"/dist/*.zip "$OUT_DIST/"
  shasum -a 256 "$OUT_DIST"/*.zip
}
SLUG=$(python3 -c 'import json, re, sys; print(re.sub(r"[^a-z0-9]", "-", json.load(open(sys.argv[1]))["name"].lower()))' "$MANIFEST")
# the public repository the release READMEs point to (owner/name)
PUBLIC_REPO=${PUBLIC_REPO:-$(cat "$ROOT/tools/public-repo.txt" 2>/dev/null || echo "iridescence-audio/norms-mpc")}
readme_public() { sed "s#@REPO@#$PUBLIC_REPO#g" "$HERE/README.public.md" > "$1"; }
# public edition: the GPL text, the third-party notices and the README inside the plugin folder (Content/), so they
# travel with the binary in every zip (the catalogue's zips hold only the plugin folder). Works in this repository
# (tools/public/NOTICE.md) and in the exported public one (NOTICE.md at the root).
licence_public() {   # <plugin source dir in the SDK copy>
  mkdir -p "$1/Content"
  cp "$ROOT/src/softcut-lib/LICENSE.txt" "$1/Content/LICENSE.txt"
  if [ -f "$ROOT/NOTICE.md" ]; then cp "$ROOT/NOTICE.md" "$1/Content/NOTICE.md"; else cp "$ROOT/tools/public/NOTICE.md" "$1/Content/NOTICE.md"; fi
  readme_public "$1/Content/README.md"
}
