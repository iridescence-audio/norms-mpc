#!/bin/sh
# Screen tests. 1) screen_hostile_test under ASan + UBSan. 2) Frame regression: eight scripts rendered for 10 s by
# nornsrt-cli with a generated input, fixed events and a pinned random seed; an FNV-1a hash over every published
# frame is compared with screen_frames.expected. Run with --update to accept new hashes (after checking the frames).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); NRT=$(cd "$HERE/.." && pwd); ROOT=$(cd "$NRT/../.." && pwd)
W=$(mktemp -d "${TMPDIR:-/tmp}/nrtscreen.XXXXXX"); trap 'rm -rf "$W"' EXIT
clang++ -std=c++17 -O1 -fsanitize=address,undefined -I"$NRT" "$HERE/screen_hostile_test.cpp" "$NRT/screen.cpp" -o "$W/hostile"
"$W/hostile" "$ROOT/upstream/norns/resources"
CLI=$("$NRT/build.sh" 2>&1 | tail -n 1)
mkdir -p "$W/home/dust/code"; ln -s "$ROOT/upstream/norns" "$W/home/norns"
for s in reels oooooo cranes mlre barcode tunnels; do ln -s "$ROOT/upstream/scripts/$s" "$W/home/dust/code/$s"; done
ln -s "$ROOT/upstream/softcut-studies" "$W/home/dust/code/softcut-studies"
python3 - "$W/in.wav" <<'PY'
import math, struct, sys, wave
w = wave.open(sys.argv[1], 'wb'); w.setnchannels(2); w.setsampwidth(2); w.setframerate(44100)
fr = bytearray(); seed = 1
for i in range(44100 * 10):   # tone bursts every 0.5 s plus a little LCG noise: onsets and levels for the scripts
    t = i / 44100.0; seed = (seed * 1103515245 + 12345) & 0x7fffffff
    env = math.exp(-8 * (t % 0.5)); v = 0.5 * env * math.sin(2 * math.pi * 220 * t) + 0.02 * (seed / 0x7fffffff - 0.5)
    s = int(max(-1, min(1, v)) * 32767); fr += struct.pack('<hh', s, s)
w.writeframes(bytes(fr)); w.close()
PY
EV="1.0:key:2:1,1.1:key:2:0,3:enc:2:3,4:enc:3:-2,5.0:key:3:1,5.1:key:3:0,6:enc:1:1"
: > "$W/got"
for s in reels/reels.lua oooooo/oooooo.lua cranes/cranes.lua mlre/mlre.lua barcode/barcode.lua tunnels/tunnels.lua \
         softcut-studies/9-query.lua softcut-studies/1-basics.lua; do
  r=$("$CLI" --home "$W/home" --script "code/$s" --seconds 10 --seed 1 --in "$W/in.wav" --events "$EV" 2>/dev/null || true)
  h=$(echo "$r" | sed -n 's/^screen: \([0-9]*\) frames published, hash \([0-9a-f]*\)$/\1 \2/p')
  ctl=$(echo "$r" | sed -n 's/.*control \([0-9.]*\) %.*/\1/p')
  echo "$s $h" >> "$W/got"; printf '%-30s %-26s control %s %%\n' "$s" "$h" "$ctl"
done
if [ "${1:-}" = "--update" ]; then cp "$W/got" "$HERE/screen_frames.expected"; echo "screen_frames.expected updated"; exit 0; fi
if diff "$HERE/screen_frames.expected" "$W/got"; then echo "screen frames: PASS"; else echo "screen frames: FAIL"; exit 1; fi
