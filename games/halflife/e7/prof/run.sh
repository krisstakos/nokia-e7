#!/bin/sh
# E7 workload profile of Half-Life. Runs INSIDE nokia-skprof:
#
#   docker run --rm -v $PWD:/work nokia-skprof sh /work/games/halflife/e7/prof/run.sh [frames per map] [maps...]
#   (-e HLPROF_REF=soft for ref_soft, -e HLPROF_EXEC="gl_vbo 1" for cvars)
#
# Builds the engine and game from the same sources and flags as the phone
# (Makefile.symbian with E7PROF=1: ARMv6+VFP, __SYMBIAN32__) as a static Linux
# binary around prof_host.c, runs it under qemu-arm -cpu arm1136 with the
# instruction/cache-counting plugin (sources/PaperBoat/e7/prof/e7insn_mt.c) and
# writes frames.csv + insn.csv (+ hot.csv) to /work/build/hlprof/run-$HLPROF_TAG. Then:
#   python3 games/halflife/e7/prof/analyze.py build/hlprof/run-<tag>
#   python3 sources/PaperBoat/e7/prof/hot.py build/hlprof/run-<tag>
#
# Game data: your own valve/ folder from HLPROF_DATA (default
# games/halflife/game-data/valve). It is only read: the run uses a scratch
# folder with links to it, so configs and saves land in build/hlprof.
set -e
FRAMES=${1:-300}
shift 2>/dev/null || true
MAPS=${*:-c1a0 c1a1 c1a2 c2a5 c3a2}
E7=/work/games/halflife/e7
PB=/work/sources/PaperBoat/e7/prof
O=/work/build/hlprof
DATA=${HLPROF_DATA:-/work/games/halflife/game-data/valve}
mkdir -p "$O"

# HLPROF_SKIPBUILD=1: profile the existing build
if [ -z "$HLPROF_SKIPBUILD" ]; then
[ -f /work/build/skprof/prefix/lib/libvorbisfile.a ] || bash /work/sources/SpaghettiKart/e7/prof/build-deps.sh
make -C "$E7" -f Makefile.symbian E7PROF=1 OUT="$O/obj" -j"$(nproc)" "$O/obj/libhalflife.a" >"$O/build.log" 2>&1 \
    || { grep -E "error|Error" "$O/build.log" | sort -u | head -40; exit 1; }

X=/work/sources/xash3d-fwgs
INC="-I$X/engine -I$X/engine/common -I$X/engine/client -I$X/engine/server -I$X/engine/platform -I$X/common \
  -I$X/public -I$X/pm_shared -I$X/filesystem -I$X/3rdparty/library_suffix/include -I$E7/platform -I$X/engine/common/imagelib \
  -I$X/engine/common/soundlib -I$X/engine/client/vgui"
arm-linux-gnueabi-gcc -O2 -march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char -D__SYMBIAN32__ -DE7PROF=1 \
    -DXASH_STATIC_LIBS=1 -DENGINE_DLL=1 -DHAVE_STRNLEN=1 -DHAVE_STRCASECMP=1 -include strings.h -std=gnu11 -w $INC \
    -c "$E7/prof/prof_host.c" -o "$O/prof_host.o"
arm-linux-gnueabi-gcc -O2 -march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -w -c "$E7/prof/gl_stub.c" -o "$O/gl_stub.o"
P=/work/build/skprof/prefix/lib
arm-linux-gnueabi-g++ -static -o "$O/hlprof" "$O/prof_host.o" "$O/gl_stub.o" -Wl,--start-group "$O/obj/libhalflife.a" \
    $P/libvorbisfile.a $P/libvorbis.a $P/libogg.a $P/libzlibstatic.a -Wl,--end-group \
    -Wl,--wrap=Host_ServerFrame -Wl,--wrap=V_RenderView -Wl,--wrap=V_PostRender -Wl,--wrap=SND_UpdateSound \
    -lpthread -lm >"$O/link.log" 2>&1 \
    || { grep -o "undefined reference to \`[^']*'" "$O/link.log" | sort -u | head -40; tail -5 "$O/link.log"; exit 1; }

gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) \
    -o "$O/libe7insn_mt.so" "$PB/e7insn_mt.c" $(pkg-config --libs glib-2.0)
fi

R=$O${HLPROF_TAG:+/run-$HLPROF_TAG}
mkdir -p "$R"
addr() { arm-linux-gnueabi-nm "$O/hlprof" | awk -v s="$1" '$3==s {print "0x"$1}'; }
M="m0=$(addr e7prof_mark_frame),m1=$(addr e7prof_mark_sv_begin),m2=$(addr e7prof_mark_sv_end)"
M="$M,m3=$(addr e7prof_mark_world_begin),m4=$(addr e7prof_mark_world_end)"
M="$M,m5=$(addr e7prof_mark_post_begin),m6=$(addr e7prof_mark_post_end)"
M="$M,m7=$(addr e7prof_mark_snd_begin),m8=$(addr e7prof_mark_snd_end)"
M="$M,m9=$(addr e7prof_mark_present_begin),ma=$(addr e7prof_mark_present_end)"
HOT="hot=$R/hot.csv,hoton=$(addr e7prof_mark_hot_on),hotoff=$(addr e7prof_mark_hot_off)"
echo "markers: $M $HOT"
arm-linux-gnueabi-nm -n -C --defined-only "$O/hlprof" > "$R/syms.txt"

# scratch game folder: directories and big files are links into $DATA (read
# only), small files are copies, so the engine's writes stay here
[ -f "$DATA/liblist.gam" ] || { echo "no Half-Life data in $DATA"; exit 1; }
H=$R/home
mkdir -p "$H/valve"
for f in "$DATA"/*; do
    b=$(basename "$f")
    [ -e "$H/valve/$b" ] && continue
    if [ -d "$f" ] || [ "$(stat -c %s "$f")" -gt 1048576 ]; then ln -s "$f" "$H/valve/$b"
    else cp "$f" "$H/valve/$b"; fi
done
if [ ! -f "$H/valve/extras.pk3" ]; then   # the touch buttons are drawn in game, as on the phone
    cp /work/build/halflife-e7/extras.pk3 "$H/valve/" 2>/dev/null || python3 - "$H/valve/extras.pk3" <<'PY'
import os, sys, zipfile
src = "/work/sources/xash3d-fwgs/3rdparty/extras/xash-extras"
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if not d.startswith(".") and not (root == src and d == "scripts")]
        for f in files:
            if not f.startswith(".") and not f.endswith(".svg"):
                p = os.path.join(root, f)
                z.write(p, os.path.relpath(p, src))
PY
fi
cd "$H"
T0=$(date +%s)
qemu-arm -cpu arm1136 \
    -plugin "$O/libe7insn_mt.so,$M,$HOT,out=$R/insn.csv,icache=16,dcache=16" \
    "$O/hlprof" "$FRAMES" "$R/frames.csv" $MAPS 2>&1 | grep -v "^$" > "$R/hlprof.log"
grep "ES2 INVALID" "$R/hlprof.log" || true   # none with ref_soft
tail -20 "$R/hlprof.log"
# (HLPROF_REF=soft profiles ref_soft; HLPROF_EXEC="gl_vbo 1" sets cvars first;
#  HLPROF_HOTLOAD=1 makes hot.csv cover level loading instead of play)
echo "qemu took $(( $(date +%s) - T0 ))s"
echo "==> $R/frames.csv $R/insn.csv"
