#!/bin/sh
# Build scsynth (SuperCollider 3.14.0, upstream/sc/supercollider d263b8c) with the core UGens linked in, plus the sch
# host driver, as a static library. Desktop by default; TARGET=arm (or arm32) for the Live II, arm64, both with the SDK
# zig (the norns plugin's two ARM targets). OUT=<file> copies the library there.
# Sound-file support is left out (NO_LIBSNDFILE) for now. Prints the output directory.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd)
TARGET=${TARGET:-desktop}
W=$(mktemp -d "${TMPDIR:-/tmp}/sch.XXXXXX"); O="$W/obj"; mkdir -p "$O"
# the project path has spaces: build through space-free links
ln -s "$ROOT/upstream/sc/supercollider" "$W/sc"; ln -s "$ROOT/upstream/sc/plugincollider/source" "$W/pc"; ln -s "$HERE" "$W/here"
SC="$W/sc"; PC="$W/pc"; HERE="$W/here"
ZIGPY=${ZIGPY:-"$ROOT/.cache/zigenv/bin/python"}
if [ "$TARGET" = arm ] || [ "$TARGET" = arm32 ] || [ "$TARGET" = arm64 ]; then
  # the plugin's targets (SDK tools/build.py ARM_TARGETS)
  if [ "$TARGET" = arm64 ]; then ZT=aarch64-linux-gnu.2.31; ZC=cortex_a55; else ZT=arm-linux-gnueabihf.2.31; ZC=cortex_a17; fi
  CC() { "$ZIGPY" -m ziglang cc -target $ZT -mcpu=$ZC "$@"; }
  CXX() { "$ZIGPY" -m ziglang c++ -target $ZT -mcpu=$ZC "$@"; }
  PLATFORM_SRC="$SC/common/SC_Filesystem_unix.cpp"
  DEFS="-DSC_LINUX"
else
  CC() { clang "$@"; }
  CXX() { clang++ "$@"; }
  PLATFORM_SRC="$SC/common/SC_Filesystem_macos.cpp $SC/common/SC_Apple.mm"
  DEFS="-DSC_DARWIN -D__ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES=0"
fi
DEFS="$DEFS -DSC_AUDIO_API=SC_AUDIO_API_PORTAUDIO -DSTATIC_PLUGINS -DSC_FFT_GREEN -DNO_LIBSNDFILE -DBOOST_ALL_NO_LIB -DNDEBUG"
INC="-I$PC/generated -I$SC/external_libraries -I$SC/external_libraries/boost -I$SC/external_libraries/boost_sync/include
 -I$SC/external_libraries/boost_lockfree -I$SC/external_libraries/nova-simd -I$SC/external_libraries/nova-tt
 -I$SC/external_libraries/TLSF-2.4.6/src -I$SC/common -I$SC/include/common -I$SC/include/server -I$SC/include/plugin_interface
 -I$SC/server/scsynth -I$SC/server/common -I$HERE"
# as upstream's build: the UGens use nova-simd (NOVA_SIMD, server/plugins/CMakeLists.txt), and -fno-math-errno
CFLAGS="${OPT:--O2} -w -fPIC -ffp-contract=off -fno-math-errno -DNOVA_SIMD $DEFS $INC"
SRCS="$SC/common/fftlib.c $SC/common/SC_fftlib.cpp $SC/common/SC_AllocPool.cpp $SC/common/SC_Errors.cpp $SC/common/Samp.cpp
 $SC/common/SC_StringBuffer.cpp $SC/common/SC_StringParser.cpp $SC/common/sc_popen.cpp $SC/common/strtod.c $SC/common/SC_Reply.cpp
 $SC/external_libraries/TLSF-2.4.6/src/tlsf.c $PLATFORM_SRC $PC/supercollider/scsynth/SC_Lib_Cintf.cpp $HERE/sch.cpp"
for f in SC_BufGen SC_ComPort SC_CoreAudio SC_Graph SC_GraphDef SC_Group SC_Lib SC_MiscCmds SC_Node SC_Rate SC_SequencedCommand SC_Str4 SC_Unit SC_UnitDef SC_World; do
  SRCS="$SRCS $SC/server/scsynth/$f.cpp"; done
for f in BinaryOpUGens ChaosUGens DelayUGens DemandUGens DynNoiseUGens FilterUGens GendynUGens GrainUGens IOUGens LFUGens MulAddUGens NoiseUGens OscUGens PanUGens PhysicalModelingUGens ReverbUGens TestUGens TriggerUGens UnaryOpUGens FFT_UGens FFTInterfaceTable FFT2InterfaceTable PartitionedConvolution PV_UGens; do
  SRCS="$SRCS $SC/server/plugins/$f.cpp"; done
for f in "$SC"/external_libraries/boost/libs/filesystem/src/*.cpp "$SC"/external_libraries/boost/libs/system/src/*.cpp; do [ -f "$f" ] && SRCS="$SRCS $f"; done
n=0
for f in $SRCS; do
  n=$((n + 1)); b="$O/$n-$(basename "$f").o"
  case "$f" in
    *.c) CC -c $CFLAGS "$f" -o "$b" ;;
    *.mm|*_macos.cpp) CXX -c -std=c++20 -ObjC++ $CFLAGS "$f" -o "$b" ;;
    *) CXX -c -std=c++20 $CFLAGS "$f" -o "$b" ;;
  esac
done
# ARM objects are ELF: archive them with zig's ar (llvm-ar), which writes the ELF symbol index. Apple's ar cannot read
# ELF and writes an empty index, and the plugin link then left every libsch symbol undefined (norms 0.19.4-0.20.0 and
# Pd Patch Host 0.1.3 as built by the release workflow; issue #1). The desktop target is Mach-O: the system ar.
case "$TARGET" in
  arm|arm32|arm64) "$ZIGPY" -m ziglang ar rcs "$W/libsch.a" "$O"/*.o ;;
  *) ar rcs "$W/libsch.a" "$O"/*.o ;;
esac
[ -n "${OUT:-}" ] && mkdir -p "$(dirname "$OUT")" && cp "$W/libsch.a" "$OUT"
echo "$W"
