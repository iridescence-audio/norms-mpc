#!/bin/sh
# Release assets for the OpenMPC catalogue, from the public builds (run each plugin's build.sh first). The catalogue
# reads one GitHub release per plugin version, tagged <id>-v<version> (several plugins share this repository, so each
# has its own tag prefix and asset pattern). Each release carries the per-build zips the catalogue's own converter
# makes from our SDK folder (open-mpc/mpc-vst-plugins tools/sdk_release.py: armv7 for Gen1, aarch64 for Gen2, each
# with install.sh and mpc-plugin.json), checked with its catalog_check.py, plus the SDK zip itself.
#
#   tools/release.sh            all three plugins -> release/<id>-v<version>/
#   tools/release.sh dustbin    one
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OPENMPC_REPO=https://github.com/open-mpc/mpc-vst-plugins.git
OPENMPC_REV=334a43e   # the catalogue tools the releases were checked with (2026-12-08)
T="$ROOT/.cache/mpc-vst-plugins"
if [ ! -d "$T/.git" ] || ! git -C "$T" cat-file -e "$OPENMPC_REV^{commit}" 2>/dev/null; then
  rm -rf "$T"; git clone -q "$OPENMPC_REPO" "$T"
fi
git -C "$T" -c advice.detachedHead=false checkout -q "$OPENMPC_REV"
REPO=$(cat "$ROOT/tools/public-repo.txt")

one() {   # id plugin-dir
  id=$1; dir="$ROOT/src/plugins/$2"
  ver=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["version"])' "$dir/plugin.json")
  folder=$(cd "$dir/build" && ls -d *" - VST - "* | head -n 1)
  sdkzip=$(ls "$dir"/dist/*-mpc.zip | head -n 1)
  python3 - "$dir/build/$folder/plugin.json" "$dir/plugin.json" <<'PY'
import json, sys
built, src = (json.load(open(p)) for p in sys.argv[1:])
for k in ("name", "manufacturer", "uid", "version"):
    if built.get(k) != src.get(k):
        sys.exit("build/ is not the public build of plugin.json (%s: %r vs %r): run build.sh" % (k, built.get(k), src.get(k)))
PY
  out="$ROOT/release/$id-v$ver"; rm -rf "$out"; mkdir -p "$out"
  echo "== $id $ver ($folder)"
  python3 "$T/tools/sdk_release.py" "$dir/build/$folder" --version "$ver" --id "$id" --repo "$REPO" --license GPL-3.0-or-later -o "$out"
  for z in "$out"/*-mpc-armv7.zip "$out"/*-mpc-aarch64.zip; do python3 "$T/tools/catalog_check.py" "$z" --catalog; done
  cp "$sdkzip" "$out/$id-$ver-mpc-sdk.zip"
  (cd "$out" && shasum -a 256 *.zip > SHA256SUMS && cat SHA256SUMS)
  echo "tag: $id-v$ver"
}

case "${1:-all}" in
  dustbin) one dustbin norns ;;
  pd-patch-host) one pd-patch-host organelle ;;
  loopback) one loopback loopback ;;
  all) one dustbin norns; one pd-patch-host organelle; one loopback loopback ;;
  *) echo "unknown plugin $1" >&2; exit 1 ;;
esac
