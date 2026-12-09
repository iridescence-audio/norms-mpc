#!/bin/sh
# norms GET MORE: download one script folder from its author's GitHub repository, as pinned in get-more.tsv
# (made by tools/gen-get-more.py), and put it in the user's script folder.
#
#   get-more.sh <get-more.tsv> <name> <code folder> [work folder]
#
# The MPC's BusyBox wget does not check TLS certificates, so trust comes from the list instead: each archive is
# the codeload tarball of a pinned commit, and the SHA-256 of its uncompressed tar must equal the one in the list
# before anything is unpacked. A tampered or changed download is refused, never installed.
# Runs on the MPC (BusyBox sh) and on macOS/Linux (curl or wget) for testing. A folder that is already there is
# left alone. Exit status: 0 installed, 1 usage/unknown name, 2 download failed, 3 checksum mismatch,
# 4 unpacking or disk error. The last line on stderr says what went wrong.
set -u
# started from inside a host process: drop every inherited descriptor except stdin/stdout/stderr
for fd in /proc/$$/fd/*; do
  n=${fd##*/}
  case "$n" in ''|*[!0-9]*) continue ;; esac
  [ "$n" -gt 2 ] && eval "exec $n>&-" 2>/dev/null
done

[ $# -ge 3 ] || { echo "usage: get-more.sh <get-more.tsv> <name> <code folder> [work folder]" >&2; exit 1; }
LIST=$1; NAME=$2; CODE=$3; WORK=${4:-${TMPDIR:-/tmp}}
TAB=$(printf '\t')
fail() { code=$1; shift; echo "$*" >&2; rm -rf "$W"; exit "$code"; }
W="$WORK/norms-get.$NAME.$$"

grep -q "^get$TAB$NAME$TAB" "$LIST" || { echo "unknown script $NAME" >&2; exit 1; }
[ -e "$CODE/$NAME" ] && { echo "$NAME is already there" >&2; exit 0; }
mkdir -p "$CODE" "$W/stage" || fail 4 "cannot write to $CODE"

sha() { if command -v sha256sum > /dev/null; then sha256sum "$1" | cut -d' ' -f1; else shasum -a 256 "$1" | cut -d' ' -f1; fi; }
fetch() {   # url file
  if command -v curl > /dev/null; then curl -fsSL --max-time 300 -o "$2" "$1"; else wget -q -T 60 -O "$2" "$1"; fi
}

MODE=full
i=0
grep "^get$TAB$NAME$TAB" "$LIST" > "$W/parts"
while IFS="$TAB" read -r _ _ mode path repo commit want _; do
  MODE=$mode; i=$((i + 1))
  echo "get $repo @ $(echo "$commit" | cut -c1-7)" >&2
  fetch "https://codeload.github.com/$repo/tar.gz/$commit" "$W/$i.tgz" || fail 2 "download failed: $repo"
  gzip -dc "$W/$i.tgz" > "$W/$i.tar" || fail 2 "download damaged: $repo"
  rm -f "$W/$i.tgz"
  got=$(sha "$W/$i.tar")
  [ "$got" = "$want" ] || fail 3 "checksum mismatch: $repo (refused)"
  dst="$W/stage/$path"; mkdir -p "$dst" || fail 4 "disk error"
  tar -xf "$W/$i.tar" -C "$dst" --strip-components=1 || fail 4 "unpacking failed: $repo"
  rm -f "$W/$i.tar"
done < "$W/parts"

S="$W/stage"
# no git data, CI, links or macOS litter; full mode also leaves out top-level tests, docs and images
find "$S" -type l -exec rm -f {} + 2>/dev/null
find "$S" \( -name .git -o -name .github -o -name .gitmodules -o -name .gitignore -o -name .DS_Store \) -exec rm -rf {} + 2>/dev/null
if [ "$MODE" = lua ]; then   # only Lua, SuperCollider, and the top-level licence and readme
  find "$S" -type f ! -name '*.lua' ! -name '*.sc' -exec sh -c '
    for f; do
      case "$f" in "$0"/*/*) rm -f "$f" ;; "$0"/LICENSE*|"$0"/COPYING*|"$0"/license*|"$0"/README*|"$0"/readme*) ;; *) rm -f "$f" ;; esac
    done' "$S" {} +
else
  rm -rf "$S/tests" "$S/docs" "$S/images"
fi
grep "^drop$TAB$NAME$TAB" "$LIST" | while IFS="$TAB" read -r _ _ p; do
  case "$p" in
    '*.'*) find "$S" -name "$p" -exec rm -f {} + 2>/dev/null ;;
    *) rm -rf "$S/$p" ;;
  esac
done
# empty folders left by the filters, deepest first
find "$S" -depth -type d -exec rmdir {} \; 2>/dev/null
[ -d "$S" ] || fail 4 "nothing left to install for $NAME"
grep "^get$TAB$NAME$TAB$MODE$TAB\.$TAB" "$LIST" | cut -f6 > "$S/.norms-rev"

# into place: a staging copy on the same drive, then one rename, so the script list never sees half a folder
P="$CODE/.$NAME.part"
rm -rf "$P"
cp -R "$S" "$P" 2>/dev/null || { rm -rf "$P"; fail 4 "could not copy to $CODE (drive full?)"; }
[ -e "$CODE/$NAME" ] && { rm -rf "$P" "$W"; echo "$NAME is already there" >&2; exit 0; }
mv "$P" "$CODE/$NAME" || { rm -rf "$P"; fail 4 "could not install $NAME"; }
rm -rf "$W"
echo "installed $NAME" >&2
exit 0
