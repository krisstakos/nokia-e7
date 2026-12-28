#!/bin/sh
# E7 workload profile of PaperBoat. Runs INSIDE nokia-skprof (the SpaghettiKart
# profile image; the third-party libraries are shared with it):
#
#   docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/PaperBoat/e7/prof/run.sh [frames] [demo|play]
#
# Builds the game + libultraship for ARMv6+VFP (same code generation as the
# phone build) as a static headless Linux binary with counting GL stubs, runs
# it under qemu-arm -cpu arm1136 with the instruction/cache-counting plugin
# (e7insn_mt.c: per-thread marker snapshots), and writes frames.csv + insn.csv
# to /work/build/pbprof[/run-$PBPROF_TAG]. Then:
#   python3 sources/PaperBoat/e7/prof/analyze.py build/pbprof
#
# Game data: pm64.o2r + paperboat.o2r from PBPROF_DATA (default: the
# emulator's E:\data\PaperBoat), made from your own ROM; nothing is downloaded.
set -e
FRAMES=${1:-1500}
SCRIPT=${2:-demo}
IKB=16
DKB=16
SK=/work/sources/SpaghettiKart/e7/prof
P=/work/sources/PaperBoat/e7/prof
O=/work/build/pbprof
DATA=${PBPROF_DATA:-/work/.eka/data/drives/e/data/PaperBoat}
mkdir -p "$O"

# PBPROF_SKIPBUILD=1: profile the existing build (another run may be using it)
if [ -z "$PBPROF_SKIPBUILD" ]; then
[ -f /work/build/skprof/prefix/.done ] || bash "$SK/build-deps.sh"

cmake -S /work/sources/PaperBoat/e7 -B "$O/game" -DCMAKE_TOOLCHAIN_FILE="$SK/armel-toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DE7_GLES2_INCLUDE=/work/docker/cxx/symbian_gles2.h >"$O/cfg.log" 2>&1 \
    || { grep -A8 "CMake Error" "$O/cfg.log" | head -40; exit 1; }
grep -q -- "-mfpu=vfp" "$O/game/CMakeCache.txt" || { echo "VFP flags missing from the game build"; exit 1; }
cmake --build "$O/game" -j"$(nproc)" >"$O/build.log" 2>&1 \
    || { grep "error" "$O/build.log" | sort -u | head -40; exit 1; }

ARCH="-O2 -march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char"
python3 "$SK/gen_gl_stubs.py" /usr/include/GLES2/gl2.h /usr/include/GLES2/gl2ext.h > "$O/gl_stubs.c"
arm-linux-gnueabi-gcc $ARCH -std=gnu2x -w -c "$O/gl_stubs.c" -o "$O/gl_stubs.o"
arm-linux-gnueabi-g++ $ARCH -std=c++20 -I/work/sources/PaperBoat/e7 -c "$P/prof_host.cpp" -o "$O/prof_host.o"
X=/work/build/skprof/prefix/lib
arm-linux-gnueabi-g++ -static -o "$O/pbprof" "$O/prof_host.o" "$O/gl_stubs.o" \
    -Wl,--start-group "$O/game/libpaperboat_e7.a" \
    $X/libtinyxml2.a $X/libspdlog.a $X/libzip.a $X/libzlibstatic.a $X/libSDL2.a -Wl,--end-group \
    -Wl,--wrap=memcpy -Wl,--wrap=memset -Wl,--wrap=pthread_mutex_lock -Wl,--wrap=pthread_create -Wl,--wrap=_ZSt11_Hash_bytesPKvjj -Wl,--wrap=CVarGetInteger -Wl,--wrap=CVarGetFloat -Wl,--wrap=CVarGetString -latomic -lpthread -lm >"$O/link.log" 2>&1 \
    || { grep -o "undefined reference to \`[^']*'" "$O/link.log" | sort -u | head -40; tail -5 "$O/link.log"; exit 1; }

gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) \
    -o "$O/libe7insn_mt.so" "$P/e7insn_mt.c" $(pkg-config --libs glib-2.0)
fi

R=$O${PBPROF_TAG:+/run-$PBPROF_TAG}
mkdir -p "$R"
addr() { arm-linux-gnueabi-nm "$O/pbprof" | awk -v s="$1" '$3==s {print "0x"$1}'; }
M="m0=$(addr e7prof_mark_frame),m1=$(addr e7prof_mark_gui_begin),m2=$(addr e7prof_mark_run_begin)"
M="$M,m3=$(addr e7prof_mark_run_end),m4=$(addr e7prof_mark_gui_end)"
M="$M,m5=$(addr e7prof_mark_audio_begin),m6=$(addr e7prof_mark_audio_end)"
M="$M,m7=$(addr e7prof_mark_game_begin),m8=$(addr e7prof_mark_game_end)"
M="$M,m9=$(addr e7prof_mark_dl_begin),ma=$(addr e7prof_mark_dl_end)"
HOT="hot=$R/hot.csv,hoton=$(addr e7prof_hot_on),hotoff=$(addr e7prof_hot_off)"
echo "markers: $M $HOT"
arm-linux-gnueabi-nm -n -C --defined-only "$O/pbprof" > "$R/syms.txt"

# a scratch SHIP_HOME with the archives; settings/saves land there, not in $DATA
H=$R/home
mkdir -p "$H"
for f in pm64.o2r paperboat.o2r; do
    [ -f "$DATA/$f" ] || { echo "missing $DATA/$f"; exit 1; }
    [ -f "$H/$f" ] || ln "$DATA/$f" "$H/$f" 2>/dev/null || cp "$DATA/$f" "$H/"
done
if [ "$SCRIPT" = play ] && [ -d "$DATA/saves" ]; then
    rm -rf "$H/saves"; cp -r "$DATA/saves" "$H/saves"
fi

cd "$H"
T0=$(date +%s)
SHIP_HOME=$H qemu-arm -cpu arm1136 \
    -plugin "$O/libe7insn_mt.so,$M,$HOT,out=$R/insn.csv,icache=$IKB,dcache=$DKB" \
    "$O/pbprof" "$FRAMES" "$R/frames.csv" "$SCRIPT"
echo "qemu took $(( $(date +%s) - T0 ))s"
echo "==> $R/frames.csv $R/insn.csv"
