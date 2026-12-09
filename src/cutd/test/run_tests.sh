#!/bin/sh
# cutd unit tests: dirty_heap_test (create must not rely on zeroed heap; ASan + UBSan) and disk_test (file jobs).
# The audio equivalence with stock crone is run_equiv.sh.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
SP="$ROOT/src/softcut-lib"; Q="$ROOT/poc/third_party/concurrentqueue"
W=$(mktemp -d "${TMPDIR:-/tmp}/cutdt.XXXXXX"); trap 'rm -rf "$W"' EXIT
mkdir -p "$W/cutd"; cp -R "$ROOT/src/cutd/." "$W/cutd/"
cp -R "$SP/include" "$SP/src" "$W/"; mkdir -p "$W/q"; cp "$Q/concurrentqueue.h" "$W/q/"
cd "$W"
SRC="cutd/crone/SoftcutClient.cpp cutd/crone/BufDiskWorker.cpp cutd/drwav_impl.cpp cutd/commands.cpp src/*.cpp"
clang++ -std=c++17 -O1 -g -fsanitize=address,undefined -Icutd -Icutd/crone -Iinclude -Iq $SRC cutd/test/dirty_heap_test.cpp -o dirty_heap
./dirty_heap && echo "dirty_heap_test: PASS"
clang++ -std=c++17 -O2 -Icutd -Icutd/crone -Iinclude -Iq $SRC cutd/test/disk_test.cpp -o disk_test
L="$ROOT/upstream/softcut-studies/lib"
./disk_test "$L/whirl1.aif" "$L/01.wav" "$W/tmp.wav" | tee disk.txt
! grep -q '^FAIL' disk.txt && echo "disk_test: PASS"
