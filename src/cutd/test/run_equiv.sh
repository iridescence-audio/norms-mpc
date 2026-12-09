#!/bin/sh
# Equivalence: stock crone vs cutd, same scripted session. Usage: run_equiv.sh [seconds]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
N="$ROOT/upstream/norns/crone/src"; S="$ROOT/upstream/softcut-lib/softcut-lib"; SP="$ROOT/src/softcut-lib"; Q="$ROOT/poc/third_party/concurrentqueue"
W=$(mktemp -d "${TMPDIR:-/tmp}/cutdeq.XXXXXX"); mkdir -p "$W/stock" "$W/shim" "$W/sc" "$W/scp" "$W/q" "$W/cutd"
for f in SoftcutClient.cpp SoftcutClient.h Bus.h Utilities.h CronePoll.h Commands.h BufDiskWorker.h; do cp "$N/$f" "$W/stock/"; done
cp "$ROOT"/poc/crone-host/shim/* "$W/shim/"; cp -R "$S/include" "$S/src" "$W/sc/"; cp -R "$SP/include" "$SP/src" "$W/scp/"; cp "$Q/concurrentqueue.h" "$W/q/"
cp -R "$ROOT/src/cutd/." "$W/cutd/"
F="-std=c++17 -O2 -ffp-contract=off -DNDEBUG ${EXTRA:-}"
cd "$W"
clang++ $F -Ishim -Istock -Isc/include -Iq -Icutd/test stock/SoftcutClient.cpp shim/commands_shim.cpp shim/bufdisk_shim.cpp sc/src/*.cpp cutd/test/render_stock.cpp -o render_stock
clang++ $F -Icutd -Icutd/crone -Iscp/include -Iq -Icutd/test cutd/crone/SoftcutClient.cpp cutd/crone/BufDiskWorker.cpp cutd/drwav_impl.cpp cutd/commands.cpp scp/src/*.cpp cutd/test/render_cutd.cpp -o render_cutd
SECS=${1:-30}
for cfg in "48000 128" "48000 37" "44100 128"; do
  set -- $cfg
  ./render_stock $1 $2 $SECS a.raw; ./render_cutd $1 $2 $SECS b.raw
  python3 -I - "$1" "$2" a.raw b.raw <<'PY'
import sys, struct, array, math
a = array.array('f'); a.frombytes(open(sys.argv[3], 'rb').read())
b = array.array('f'); b.frombytes(open(sys.argv[4], 'rb').read())
diff = [abs(x - y) for x, y in zip(a, b)]
mx = max(diff) if diff else 0.0
ident = open(sys.argv[3], 'rb').read() == open(sys.argv[4], 'rb').read()
peak = max(abs(x) for x in a) if a else 0.0
rms = math.sqrt(sum(x * x for x in a) / max(1, len(a)))
first = next((i for i, d in enumerate(diff) if d > 0), -1)
print(f"sr {sys.argv[1]} block {sys.argv[2]}: samples {len(a)}, bit-identical: {ident}, max |diff| {mx:.3g}, "
      f"first diff at frame {first // 2 if first >= 0 else '-'}, output peak {peak:.3f} rms {rms:.4f}")
PY
done
