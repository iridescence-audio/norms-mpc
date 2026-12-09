#!/bin/sh
# Download the norns scripts that run in norms but can't ship inside it (Cranes, mlre, Reels, Tunnels, awake,
# softcut-studies, mosaic, n.kria, wrms and more; list and pins in tools/norms-extra-scripts.txt). Each comes from its
# author's own repository at the commit norms was tested with. Copy the folders in the output's code/ folder to
# "MPC Documents/norms/code/" on the MPC's drive, then reload norms. They are for your own use: most of these
# repositories carry no licence, so don't redistribute them.
#
#   tools/get-scripts.sh                    all of them, into ./norms-scripts/code
#   tools/get-scripts.sh cranes mlre awake  only these (dependencies such as nb are not added automatically)
#   tools/get-scripts.sh --list             show what's available
#   OUT=/Volumes/MPC/MPC\ Documents/norms tools/get-scripts.sh cranes   straight onto a mounted drive
#
# Needs git. Safe to re-run: a folder already at its pinned commit is skipped.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
LIST="$HERE/norms-extra-scripts.txt"
OUT=${OUT:-$PWD/norms-scripts}
CODE="$OUT/code"
CACHE="$OUT/.git-cache"
SPARSE='/**/*.lua
/*.lua
/**/*.sc
/*.sc
/LICENSE*
/COPYING*
/license*
/README*
/readme*'

entries() { grep -v -E '^#|^drop |^[[:space:]]*$' "$LIST"; }

if [ "${1:-}" = --list ]; then entries | cut -f1 | column 2>/dev/null || entries | cut -f1; exit 0; fi
command -v git > /dev/null || { echo "get-scripts: git is needed" >&2; exit 1; }
for want in "$@"; do entries | cut -f1 | grep -qx "$want" || { echo "get-scripts: unknown script '$want' (see --list)" >&2; exit 1; }; done

mkdir -p "$CODE" "$CACHE"
TAB=$(printf '\t'); ok=0; failed=""
entries > "$CACHE/.list"
while IFS="$TAB" read -r name url rev mode; do
  if [ $# -gt 0 ]; then
    hit=no; for want in "$@"; do [ "$want" = "$name" ] && hit=yes; done
    [ $hit = yes ] || continue
  fi
  dst="$CODE/$name"
  if [ -f "$dst/.norms-rev" ] && [ "$(cat "$dst/.norms-rev")" = "$rev" ]; then echo "ok      $name"; ok=$((ok+1)); continue; fi
  echo "fetch   $name ($url @ $(echo "$rev" | cut -c1-7))"
  g="$CACHE/$name"; rm -rf "$g"; mkdir -p "$g"
  if ! (
    git -C "$g" init -q && git -C "$g" remote add origin "$url"
    if [ "$mode" = lua ]; then
      git -C "$g" config core.sparseCheckout true; git -C "$g" config core.sparseCheckoutCone false
      printf '%s\n' "$SPARSE" > "$g/.git/info/sparse-checkout"
      git -C "$g" fetch -q --depth 1 --filter=blob:none origin "$rev"
    else
      git -C "$g" fetch -q --depth 1 origin "$rev"
    fi
    git -C "$g" -c advice.detachedHead=false checkout -q FETCH_HEAD
    [ "$mode" = lua ] || git -C "$g" submodule update -q --init --recursive --depth 1
  ) < /dev/null; then
    echo "  failed: $name (moved or deleted upstream?)" >&2; failed="$failed $name"; rm -rf "$g"; continue
  fi
  # copy without git data, CI, tests, docs and top-level images (as the personal build does)
  rm -rf "$dst"; mkdir -p "$dst"
  (cd "$g" && tar cf - --exclude .git --exclude .github --exclude .DS_Store --exclude ./tests --exclude ./docs \
    --exclude ./images .) | (cd "$dst" && tar xf -)
  if [ "$name" = softcut-studies ]; then find "$dst" -name '*.png' -delete; fi
  for f in $(grep '^drop ' "$LIST" | cut -d' ' -f2); do if [ "${f%%/*}" = "$name" ]; then rm -f "$CODE/$f"; fi; done
  echo "$rev" > "$dst/.norms-rev"
  rm -rf "$g"; ok=$((ok+1))
done < "$CACHE/.list"
rm -rf "$CACHE"

echo
echo "$ok script folder(s) in $CODE"
[ -z "$failed" ] || echo "not fetched:$failed" >&2
echo "Copy the folders in code/ to \"MPC Documents/norms/code/\" on the MPC, then reload norms."
case " $* " in *" hs010 "*|*" thorns "*|*" mosaic "*|*" tetra "*|*" dreamsequence "*)
  case " $* " in *" nb "*) ;; *) echo "Note: that script needs the nb library: add it with  tools/get-scripts.sh nb" ;; esac ;;
esac
[ -z "$failed" ]
