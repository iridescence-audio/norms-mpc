#!/bin/sh
# Host-level tests of the norns plugin (desktop build from ../build.sh; run that first). Each loads the native
# dylib from a copy of the packaged folder (so Content/home resolves as on the MPC) and drives it in real time:
#   cranes_host  K2 record / K2 loop through the K2 parameter; the loop must play after the input stops
#   screen_host  Screen on: Status shows code and port; page, SSE frames, a grid press over HTTP; Screen off closes
#   state_host   project state through effGetChunk/effSetChunk (A -> edited -> B -> B's chunk)
#   clock_host   the MPC's transport (playing, an 8-beat loop): read, unwrapped, logged; Clock = MPC tempo
#   enc_host     a Q-Link turned 80 steps one way: E2 is re-centred, never reaches an end (endless encoders)
#   twin_host    two instances in one process (B made from A's chunk, both barcode), processed together for 20 s
#   bufstate_host a Cranes loop recorded in A comes back in B from the saved chunk (buffers + voice state)
#   buffers_host Cranes -> oooooo: runtime rebuilt with 2^24-frame buffers (manifest), audio keeps flowing
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); PLUG=$(cd "$HERE/.." && pwd); ROOT=$(cd "$PLUG/../../.." && pwd)
W=$(mktemp -d "${TMPDIR:-/tmp}/nrnstest.XXXXXX"); trap 'rm -rf "$W"' EXIT
# the edition built last by default; EDITION=personal tests build-personal/
B="$PLUG/build"; [ "${EDITION:-public}" = personal ] && B="$PLUG/build-personal"
cp -R "$B"/*" - VST - "* "$W/pkg"; cp "$B"/native/*.dylib "$W/pkg/VST/norns.dylib"
# the tests drive Cranes: the public edition doesn't bundle it (no licence), so it is added to the test copy only
C="$W/pkg/Content/home/dust/code/cranes"
[ -d "$C" ] || { [ -d "$ROOT/upstream/scripts/cranes" ] || { echo "tests need upstream/scripts/cranes (tools/upstream/fetch.sh cranes)" >&2; exit 1; }; rsync -a --exclude .git "$ROOT/upstream/scripts/cranes/" "$C/"; }
for t in cranes_host screen_host state_host buffers_host enc_host bufstate_host twin_host clock_host; do clang++ -std=c++17 -O1 -I"$ROOT/upstream/mpc-plugin-builder-sdk/framework" "$HERE/$t.cpp" -o "$W/$t"; done
fail=0
echo "== cranes_host (12 s)"
PACE=1 "$W/cranes_host" "$W/pkg/VST/norns.dylib" 2>/dev/null > "$W/c.txt"; tail -n 7 "$W/c.txt"
awk '/input silent/ { for (i = 1; i < NF; i++) if ($i == "rms" && $(i + 1) + 0 < 0.05) bad = 1 } END { exit bad }' "$W/c.txt" && echo "cranes: PASS (loop plays)" || { echo "cranes: FAIL"; fail=1; }
echo "== screen_host (12 s)"
"$W/screen_host" "$W/pkg/VST/norns.dylib" 12 > "$W/s.txt" 2>/dev/null &
until grep -q 'at 2 s' "$W/s.txt" 2>/dev/null; do sleep 0.2; done
C=$(grep -o 'Screen "[0-9]*' "$W/s.txt" | head -n 1 | grep -o '[0-9]*$'); P=$(grep -o ':[0-9]*"' "$W/s.txt" | head -n 1 | tr -dc 0-9)
B="http://127.0.0.1:$P"
page=$(curl -s -o /dev/null -w '%{http_code}' "$B/"); bad=$(curl -s -o /dev/null -w '%{http_code}' "$B/events?c=000000")
curl -s -N --max-time 3 "$B/events?c=$C" > "$W/sse.txt" &
sleep 0.5; g=$(curl -s -o /dev/null -w '%{http_code}' -X POST "$B/input?c=$C&gx=1&gy=1&gz=1"); curl -s -o /dev/null -X POST "$B/input?c=$C&gx=1&gy=1&gz=0"
wait
frames=$(grep -c '^data: ' "$W/sse.txt" || true); grids=$(grep -c '^event: grid' "$W/sse.txt" || true)
echo "page $page, wrong code $bad, grid press $g, $frames screen events, $grids grid events"; grep -E 'Status' "$W/s.txt"
[ "$page" = 200 ] && [ "$bad" = 403 ] && [ "$g" = 204 ] && [ "$frames" -ge 1 ] && [ "$grids" -ge 1 ] && grep -q 'end: Status "cranes"  Screen "off"' "$W/s.txt" \
  && echo "screen: PASS" || { echo "screen: FAIL"; fail=1; }
echo "== state_host (8 s)"
"$W/state_host" "$W/pkg/VST/norns.dylib" 2>/dev/null | tee "$W/st.txt"
grep -q 'B after 5 s: "rev_pre_delay": 80.0' "$W/st.txt" && grep -q 'B script: cranes' "$W/st.txt" && echo "state: PASS" || { echo "state: FAIL"; fail=1; }
echo "== buffers_host (9 s)"
"$W/buffers_host" "$W/pkg/VST/norns.dylib" 2> "$W/b.err" | tee "$W/b.txt"
grep -q 'rebuilt with 2 x 2^24 frames for oooooo' "$W/b.err" && grep -q '8.5 s: Script "oooooo" Status "oooooo"' "$W/b.txt" \
  && echo "buffers: PASS" || { echo "buffers: FAIL"; fail=1; }
echo "== clock_host (12 s)"
"$W/clock_host" "$W/pkg/VST/norns.dylib" 2>"$W/clk.err" | tee "$W/clk.txt"
grep "norns: transport" "$W/clk.err" | tail -n 3
last=$(grep "norns: transport" "$W/clk.err" | tail -n 1)
play=$(grep "norns: transport.*playing 1" "$W/clk.err" | tail -n 1)
grid=$(echo "$play" | awk '{for(i=1;i<NF;i++){if($i=="ppq")p=$(i+1);if($i=="beat")b=$(i+1);if($i=="bar")l=$(i+1)}; r=(b-p)/l; d=r-int(r+0.5); if(d<0)d=-d; print (d<0.001)?"on":"off"}')
echo "beat line on the MPC's bar grid while playing: $grid"
echo "$last" | grep -q "playing 0" && echo "$last" | grep -q "starts 1 stops 1" && echo "$last" | grep -q "clock 1" \
  && [ "$(echo "$last" | sed 's/.*jumps \([0-9]*\).*/\1/')" -ge 2 ] && [ "$grid" = on ] && echo "clock: PASS" || { echo "clock: FAIL"; exit 1; }
echo "== enc_host (4 s)"
"$W/enc_host" "$W/pkg/VST/norns.dylib" 2>/dev/null | tee "$W/e.txt"
grep -q 'endless: PASS' "$W/e.txt" && echo "encoders: PASS" || { echo "encoders: FAIL"; fail=1; }
echo "== bufstate_host (17 s)"
"$W/bufstate_host" "$W/pkg/VST/norns.dylib" 2>/dev/null | tee "$W/bs.txt"
grep -q 'restored loop: PASS' "$W/bs.txt" && echo "buffer state: PASS" || { echo "buffer state: FAIL"; fail=1; }
echo "== twin_host (20 s)"
"$W/twin_host" "$W/pkg/VST/norns.dylib" 20 2>/dev/null | tee "$W/tw.txt"
grep -q 'twin: survived' "$W/tw.txt" && grep -q 'B status "barcode"' "$W/tw.txt" && echo "twin: PASS" || { echo "twin: FAIL"; fail=1; }
exit $fail
