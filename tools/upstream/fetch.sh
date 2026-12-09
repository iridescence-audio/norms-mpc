#!/bin/sh
# Fetch every third-party source the public builds read, at the pinned commits in upstream.lock, into the paths the
# build scripts expect (upstream/..., poc/third_party/...). Safe to re-run: a clone already at its pin is skipped,
# one at another commit is moved to the pin. Lua 5.3.6 is unpacked from the tracked tarball.
#
#   tools/upstream/fetch.sh            everything in upstream.lock
#   tools/upstream/fetch.sh norns      only lock paths containing "norns"
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
LOCK="$ROOT/tools/upstream/upstream.lock"
FILTER=${1:-}
SPARSE='/**/*.lua
/*.lua
/**/*.sc
/*.sc
/LICENSE*
/COPYING*
/license*
/README*
/readme*'

fetch() {   # path url commit mode
  dir="$ROOT/$1"; url=$2; rev=$3; mode=$4
  if [ -d "$dir/.git" ] && [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null)" = "$rev" ]; then echo "ok      $1"; return; fi
  echo "fetch   $1 @ $(echo "$rev" | cut -c1-7)"
  mkdir -p "$dir"
  [ -d "$dir/.git" ] || git -C "$dir" init -q
  git -C "$dir" remote get-url origin > /dev/null 2>&1 || git -C "$dir" remote add origin "$url"
  if [ "$mode" = sparse ]; then
    git -C "$dir" config core.sparseCheckout true
    git -C "$dir" config core.sparseCheckoutCone false
    printf '%s\n' "$SPARSE" > "$dir/.git/info/sparse-checkout"
    git -C "$dir" fetch -q --depth 1 --filter=blob:none origin "$rev"
  else
    git -C "$dir" fetch -q --depth 1 origin "$rev"
  fi
  git -C "$dir" -c advice.detachedHead=false checkout -q FETCH_HEAD
  case "$mode" in
    recursive) git -C "$dir" submodule update -q --init --recursive --depth 1 ;;
    sub=*) for s in $(echo "${mode#sub=}" | tr ',' ' '); do git -C "$dir" submodule update -q --init --depth 1 -- "$s"; done ;;
  esac
}

grep -v '^#' "$LOCK" | while IFS="$(printf '\t')" read -r path url rev mode; do
  [ -n "$path" ] || continue
  case "$path" in *"$FILTER"*) fetch "$path" "$url" "$rev" "$mode" ;; esac
done

L="$ROOT/poc/third_party/lua-5.3.6"
if [ ! -f "$L/src/lua.h" ]; then
  echo "unpack  poc/third_party/lua-5.3.6"
  (cd "$ROOT/poc/third_party" && tar xzf lua-5.3.6.tar.gz)
fi
# the zig cross compiler (as the SDK installs it, at the version the releases were built with); the plugin builds,
# libpd, scsynth and nornsrt use it from .cache/zigenv. ZENV elsewhere: point ZENV (and ZIGPY=$ZENV/bin/python) at it.
ZIGVER=0.17.1
Z="$ROOT/.cache/zigenv"
if [ ! -x "$Z/bin/python" ]; then
  echo "install .cache/zigenv (ziglang $ZIGVER, about 50 MB)"
  python3 -m venv "$Z"
  "$Z/bin/python" -m pip install -q --disable-pip-version-check "ziglang==$ZIGVER"
fi
echo "done: upstream sources at their pins"
