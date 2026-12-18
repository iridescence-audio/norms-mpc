#!/bin/sh
# Build libpd (Pure Data 0.56.5 embedded) as a static library for the Organelle plugin.
#   upstream/organelle/libpd @ ba0dc63 (pure-data submodule @ f009fd8, "0.56-5"); the pins MPC 3 CE uses on the Live II.
# TARGET=desktop (default, the Mac: tests and the CLI) | arm32 (Live II) | arm64. OUT=<file> copies the library there.
#
# Flags as MPC 3 CE's vst2/pd-engine (MIT): -DPDINSTANCE -DPDTHREADS (one Pd instance per plugin instance), and
# LIBPD_EMBED_NO_SIGNALS: libpd_init must not set SIGFPE to "ignored" for the whole MPC process (patched below in a
# copy; upstream stays untouched). No HAVE_LIBDL: Pd never dlopen()s an external, so the .pd_linux binaries that
# patches carry are never loaded into the MPC's (root) process; the externals the patches need are built in
# (src/organelle/externals). Pd's own "extra" objects (bonk~, fiddle~, sigmund~, ...) are included.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd)
TARGET=${TARGET:-desktop}
W=$(mktemp -d "${TMPDIR:-/tmp}/pdlib.XXXXXX"); O="$W/obj"; mkdir -p "$O"
cp -R "$ROOT/upstream/organelle/libpd/libpd_wrapper" "$W/libpd_wrapper"
ln -s "$ROOT/upstream/organelle/libpd/pure-data" "$W/pure-data"
# libpd-embed (as MPC 3 CE's libpd-embed.patch): keep MPC's SIGFPE handler
python3 - "$W/libpd_wrapper/z_libpd.c" <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
a = "#ifndef __EMSCRIPTEN__\n  signal(SIGFPE, SIG_IGN);"
assert a in s, "z_libpd.c changed: check the SIGFPE line"
s = s.replace(a, "#if !defined(__EMSCRIPTEN__) && !defined(LIBPD_EMBED_NO_SIGNALS)\n  signal(SIGFPE, SIG_IGN);", 1)
open(p, "w").write(s)
PY
# path mapping for the Organelle's absolute paths (/tmp/patch, /usbdrive, /root/version): sys_open and sys_fopen ask
# pdorg_pathmap (defined in src/organelle/externals/orgext.c, set by the runtime) first. s_path.c is compiled from a
# patched copy; the upstream tree stays untouched.
cp "$ROOT/upstream/organelle/libpd/pure-data/src/s_path.c" "$W/s_path.c"
python3 - "$W/s_path.c" <<'PY2'
import sys
p = sys.argv[1]; s = open(p).read()
decl = "extern int (*pdorg_pathmap)(const char *in, char *out, int size);\n"
a = "int sys_open(const char *path, int oflag, ...)\n{\n    int i, fd;\n    char pathbuf[MAXPDSTRING];\n    sys_bashfilename(path, pathbuf);\n    if (oflag & O_CREAT)"
assert s.count(a) == 1, "s_path.c changed: check sys_open"
s = s.replace(a, a.replace("    sys_bashfilename(path, pathbuf);", "    if (!pdorg_pathmap || !pdorg_pathmap(path, pathbuf, MAXPDSTRING)) sys_bashfilename(path, pathbuf);"), 1)
b = "  char namebuf[MAXPDSTRING];\n  sys_bashfilename(filename, namebuf);\n  return fopen(namebuf, mode);"
assert s.count(b) == 1, "s_path.c changed: check sys_fopen"
s = s.replace(b, b.replace("  sys_bashfilename(filename, namebuf);", "  if (!pdorg_pathmap || !pdorg_pathmap(filename, namebuf, MAXPDSTRING)) sys_bashfilename(filename, namebuf);"), 1)
# writing a file into a folder that is not there yet: make the folders (patches ship without their empty folders,
# git keeps none; on an Organelle they came with the patch's zip)
mk = """
static void pdorg_mkparents(const char *path)
{
    char buf[MAXPDSTRING];
    size_t i;
    snprintf(buf, sizeof buf, "%s", path);
    for (i = 1; buf[i]; i++)
        if (buf[i] == '/') { buf[i] = 0; mkdir(buf, 0755); buf[i] = '/'; }
}
"""
c = "        fd = open(pathbuf, oflag, mode);\n    }"
assert s.count(c) == 1, "s_path.c changed: check sys_open's O_CREAT branch"
s = s.replace(c, "        fd = open(pathbuf, oflag, mode);\n        if (fd < 0 && errno == ENOENT) { pdorg_mkparents(pathbuf); fd = open(pathbuf, oflag, mode); }\n    }", 1)
f = "  return fopen(namebuf, mode);"
assert s.count(f) == 1
s = s.replace(f, "  {\n    FILE *fp = fopen(namebuf, mode);\n    if (!fp && errno == ENOENT && (strchr(mode, 'w') || strchr(mode, 'a'))) { pdorg_mkparents(namebuf); fp = fopen(namebuf, mode); }\n    return fp;\n  }", 1)
s = s.replace('#include "m_private_utils.h"\n', '#include "m_private_utils.h"\n#include <sys/stat.h>\n#include <errno.h>\n' + decl + mk, 1)
open(p, "w").write(s)
PY2
# a number as an array name ([tabread4~ $1] in a [clone]: $1 is the copy's number): Pd 0.54+ says "expected symbolic
# array name"; the Pd versions on the Organelle took the number as the name ("3"), which those patches rely on
cp "$ROOT/upstream/organelle/libpd/pure-data/src/d_array.c" "$W/d_array.c"
python3 - "$W/d_array.c" <<'PY4'
import sys
p = sys.argv[1]; s = open(p).read()
a = """        if (argv[i].a_type != A_SYMBOL)
            pd_error(owner,
                "expected symbolic array name, got number instead"),
                v->v_vec[i].d_symbol = &s_;"""
assert s.count(a) == 1, "d_array.c changed: check the array-name check"
s = s.replace(a, """        if (argv[i].a_type == A_FLOAT)
        {
            char nb[32];
            snprintf(nb, sizeof nb, "%g", argv[i].a_w.w_float);
            v->v_vec[i].d_phase = MAX_PHASE;
            v->v_vec[i].d_symbol = gensym(nb);
        }
        else if (argv[i].a_type != A_SYMBOL)
            pd_error(owner,
                "expected symbolic array name, got number instead"),
                v->v_vec[i].d_symbol = &s_;""", 1)
open(p, "w").write(s)
PY4
# [declare -path] checks that the folder exists with access(): through the path mapping too, so the Organelle's
# paths and its case-insensitive FAT drive (folders named in another case) work for declared folders as for files
cp "$ROOT/upstream/organelle/libpd/pure-data/src/g_canvas.c" "$W/g_canvas.c"
python3 - "$W/g_canvas.c" <<'PY5'
import sys
p = sys.argv[1]; s = open(p).read()
a = """static int check_exists(const char*path)
{
    char pathbuf[MAXPDSTRING];
    sys_bashfilename(path, pathbuf);"""
assert s.count(a) == 1, "g_canvas.c changed: check check_exists"
s = s.replace(a, """extern int (*pdorg_pathmap)(const char *in, char *out, int size);
static int check_exists(const char*path)
{
    char pathbuf[MAXPDSTRING];
    if (!pdorg_pathmap || !pdorg_pathmap(path, pathbuf, MAXPDSTRING)) sys_bashfilename(path, pathbuf);""", 1)
open(p, "w").write(s)
PY5
# externals built in (src/organelle/externals/orgext.c registers them): copied flat so that no source picks up a
# bundled, older m_pd.h from its own folder
mkdir -p "$W/ext"
U="$ROOT/upstream/organelle"
cp "$ROOT"/src/organelle/externals/*.c "$U"/clocker/clocker.c "$U"/clocker/clockfill.c "$U"/clocker/midiclocker.c \
   "$U/pdx-ggee/filters/moog~.c" "$U/pdx-hcs/folder_list.c" "$U/pdx-midifile/midifile.c" \
   "$U/Organelle_Patches/Synthesizers/Zone/CG-Pd-Library-Local/sampling/waveplayer~.c" "$W/ext/"
# C&G's waveplayer~ opens files with fopen(): through orgext_fopen (relative paths = the patch's folder)
python3 - "$W/ext/waveplayer~.c" <<'PY3'
import re, sys
p = sys.argv[1]; s = open(p).read()
s, n = re.subn(r"\bfopen\(", "orgext_fopen(", s)
assert n >= 1, "waveplayer~.c: no fopen() call found"
s = s.replace('#include "m_pd.h"', '#include "m_pd.h"\nFILE *orgext_fopen(const char *, const char *);', 1)
open(p, "w").write(s)
PY3
# hcs folder_list: its glob() call goes through orgext_glob (the same path mapping)
python3 - "$W/ext/folder_list.c" <<'PY2'
import re, sys
p = sys.argv[1]; s = open(p).read()
s, n = re.subn(r"\bglob\(", "orgext_glob(", s)
assert n >= 1, "folder_list.c: no glob() call found"
s = s.replace("#include <glob.h>", "#include <glob.h>\nint orgext_glob(const char *, int, int (*)(const char *, int), glob_t *);", 1)
open(p, "w").write(s)
PY2
ZIGPY=${ZIGPY:-"$ROOT/.cache/zigenv/bin/python"}
case "$TARGET" in
  arm|arm32) CC() { "$ZIGPY" -m ziglang cc -target arm-linux-gnueabihf.2.31 -mcpu=cortex_a17 "$@"; }; PLAT="-DHAVE_ENDIAN_H -DHAVE_ALLOCA_H -fPIC" ;;
  arm64)     CC() { "$ZIGPY" -m ziglang cc -target aarch64-linux-gnu.2.31 -mcpu=cortex_a55 "$@"; }; PLAT="-DHAVE_ENDIAN_H -DHAVE_ALLOCA_H -fPIC" ;;
  *)         CC() { clang "$@"; }; PLAT="-DHAVE_ALLOCA_H -DHAVE_MACHINE_ENDIAN_H -D_DARWIN_C_SOURCE -fPIC" ;;
esac
P="$W/pure-data/src"; E="$W/pure-data/extra"; L="$W/libpd_wrapper"
CFLAGS="-DPD -DUSEAPI_DUMMY -DPD_INTERNAL -DHAVE_UNISTD_H -DLIBPD_EXTRA -DPDINSTANCE -DPDTHREADS -DLIBPD_EMBED_NO_SIGNALS
 -DLIBPD_NO_NUMERIC -I$L -I$L/util -I$P $PLAT ${OPT:--O2} -fno-strict-aliasing -ffp-contract=off -w -fvisibility=hidden"
SRCS=""
for f in d_arithmetic d_ctl d_dac d_delay d_fft d_fft_fftsg d_filter d_global d_math d_misc d_osc d_resample \
  d_soundfile d_soundfile_aiff d_soundfile_caf d_soundfile_next d_soundfile_wave d_ugen g_all_guis g_array g_bang \
  g_clone g_editor g_editor_extras g_graph g_guiconnect g_io g_mycanvas g_numbox g_radio g_readwrite g_rtext \
  g_scalar g_slider g_template g_text g_toggle g_traversal g_undo g_vumeter m_atom m_binbuf m_class m_conf m_glob \
  m_memory m_obj m_pd m_sched s_audio s_audio_dummy s_inter s_inter_gui s_loader s_main s_net s_print s_utf8 \
  x_acoustics x_arithmetic x_array x_connective x_file x_gui x_interface x_list x_midi x_misc x_net x_scalar x_text \
  x_time x_vexp x_vexp_if x_vexp_fun; do SRCS="$SRCS $P/$f.c"; done
# (Pd's pd~ and stdout are replaced by src/organelle/externals/pdtilde.c: a second libpd instance, no subprocess)
for f in bob~/bob~ bonk~/bonk~ choice/choice fiddle~/fiddle~ loop~/loop~ lrshift~/lrshift~ pique/pique sigmund~/sigmund~; do
  SRCS="$SRCS $E/$f.c"; done
SRCS="$SRCS $W/s_path.c $W/d_array.c $W/g_canvas.c $W/ext/*.c"
SRCS="$SRCS $L/s_libpdmidi.c $L/x_libpdreceive.c $L/z_hooks.c $L/z_libpd.c"
n=0
for f in $SRCS; do n=$((n + 1)); CC -c $CFLAGS "$f" -o "$O/$n-$(basename "$f" .c).o" & 
  [ $((n % 8)) -eq 0 ] && wait; done; wait
nsrc=$(for f in $SRCS; do echo x; done | wc -l); nobj=$(ls "$O" | wc -l)
[ "$nsrc" -eq "$nobj" ] || { echo "pdlib: $nobj of $nsrc sources compiled (see the errors above)" >&2; exit 1; }
rm -f "$W/libpd.a"
# ARM objects are ELF: archive them with zig's ar (llvm-ar), which writes the ELF symbol index. Apple's ar cannot read
# ELF and writes an empty index, and the plugin link then left every libpd symbol undefined (norms 0.19.4-0.20.0 and
# Pd Patch Host 0.1.3 as built by the release workflow; issue #1). The desktop target is Mach-O: the system ar.
case "$TARGET" in
  arm|arm32|arm64) "$ZIGPY" -m ziglang ar rcs "$W/libpd.a" "$O"/*.o ;;
  *) ar rcs "$W/libpd.a" "$O"/*.o ;;
esac
[ -n "${OUT:-}" ] && mkdir -p "$(dirname "$OUT")" && cp "$W/libpd.a" "$OUT"
echo "$W"
