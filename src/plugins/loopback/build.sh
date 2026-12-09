#!/bin/sh
# Build Loopback with the pinned SDK in a space-free temp copy (zig breaks on spaces in paths).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
W=$(mktemp -d "${TMPDIR:-/tmp}/lback.XXXXXX")
. "$HERE/../sdk_env.sh"   # EDITION (public | personal), the SDK copy in $W/sdk, FOLDER, SLUG
P="$W/sdk/plugins/loopback"; mkdir -p "$P/src"
cp "$MANIFEST" "$P/plugin.json"; cp "$HERE/ui.json" "$P/"
if [ "$EDITION" = public ]; then readme_public "$P/README.md"; licence_public "$P"; else cp "$HERE/README.md" "$P/"; fi
cp "$HERE"/src/*.cpp "$ROOT"/src/loopback/alsa_hook.cpp "$ROOT"/src/loopback/alsa_hook.h "$P/src/"
cd "$W/sdk" && python3 tools/build.py plugins/loopback $EDITION_DEFINE ${BUILD_ARGS:-}
.sdk-tools/host_sim plugins/loopback/build/native/$SLUG.dylib test --seconds 2 | tail -n 4
python3 tools/package.py plugins/loopback | tail -n 3
sdk_save_cache
sdk_copy_out plugins/loopback
