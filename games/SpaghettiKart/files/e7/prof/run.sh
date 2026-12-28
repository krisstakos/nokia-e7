#!/bin/sh
# E7 workload profile of SpaghettiKart. Runs INSIDE nokia-skprof:
#
#   docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/SpaghettiKart/e7/prof/run.sh [frames]
#
# Builds the game + libultraship for ARMv6+VFP (same code generation as the
# phone build) as a static headless Linux binary with counting GL stubs, runs
# it under qemu-arm -cpu arm1136 with the instruction/cache-counting plugin
# from the c1/sm64 profilers, and writes frames.csv + insn.csv to
# /work/build/skprof/. Then: python3 sources/SpaghettiKart/e7/prof/analyze.py build/skprof
#
# Game data: mk64.o2r + spaghetti.o2r from SKPROF_DATA (default: the emulator's
# C:\data\SpaghettiKart), made from your own ROM; nothing is downloaded.
set -e
FRAMES=${1:-1500}
IKB=${2:-16}
DKB=${3:-16}
P=/work/sources/SpaghettiKart/e7/prof
O=/work/build/skprof
DATA=${SKPROF_DATA:-/work/.eka/data/drives/c/data/SpaghettiKart}
mkdir -p "$O"

[ -f "$O/prefix/.done" ] || bash "$P/build-deps.sh"

cmake -S /work/sources/SpaghettiKart/e7 -B "$O/game" -DCMAKE_TOOLCHAIN_FILE="$P/armel-toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DE7_GLES2_INCLUDE=/work/docker/cxx/symbian_gles2.h >"$O/cfg.log" 2>&1 \
    || { grep -A8 "CMake Error" "$O/cfg.log" | head -40; exit 1; }
# the arch flags must be in the compile lines (a stale cache loses them)
grep -q -- "-mfpu=vfp" "$O/game/CMakeCache.txt" || { echo "VFP flags missing from the game build"; exit 1; }
cmake --build "$O/game" -j"$(nproc)" >"$O/build.log" 2>&1 \
    || { grep "error" "$O/build.log" | sort -u | head -40; exit 1; }

ARCH="-O2 -march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char"
python3 "$P/gen_gl_stubs.py" /usr/include/GLES2/gl2.h /usr/include/GLES2/gl2ext.h > "$O/gl_stubs.c"
arm-linux-gnueabi-gcc $ARCH -std=gnu2x -w -c "$O/gl_stubs.c" -o "$O/gl_stubs.o"
arm-linux-gnueabi-g++ $ARCH -std=c++20 -I/work/sources/SpaghettiKart/e7 -c "$P/prof_host.cpp" -o "$O/prof_host.o"
X=$O/prefix/lib
arm-linux-gnueabi-g++ -static -o "$O/skprof" "$O/prof_host.o" "$O/gl_stubs.o" \
    -Wl,--start-group "$O/game/libspaghettikart_e7.a" \
    $X/libtinyxml2.a $X/libspdlog.a $X/libzip.a $X/libzlibstatic.a $X/libSDL2.a \
    $X/libvorbisfile.a $X/libvorbis.a $X/libogg.a -Wl,--end-group -Wl,--wrap=memcpy -Wl,--wrap=memset -Wl,--wrap=pthread_mutex_lock -latomic -lpthread -lm >"$O/link.log" 2>&1 \
    || { grep -o "undefined reference to \`[^']*'" "$O/link.log" | sort -u | head -40; tail -5 "$O/link.log"; exit 1; }

gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) \
    -o "$O/libe7insn.so" /work/sources/c1/prof/e7insn.c $(pkg-config --libs glib-2.0)

# SKPROF_TAG: a separate output dir (runs can go in parallel against one build)
R=$O${SKPROF_TAG:+/run-$SKPROF_TAG}
mkdir -p "$R"
addr() { arm-linux-gnueabi-nm "$O/skprof" | awk -v s="$1" '$3==s {print "0x"$1}'; }
M="m0=$(addr e7prof_mark_frame),m1=$(addr e7prof_mark_gui_begin),m2=$(addr e7prof_mark_run_begin)"
M="$M,m3=$(addr e7prof_mark_run_end),m4=$(addr e7prof_mark_gui_end)"
M="$M,m5=$(addr e7prof_mark_audio_begin),m6=$(addr e7prof_mark_audio_end)"
HOT="hot=$R/hot.csv,hoton=$(addr e7prof_hot_on),hotoff=$(addr e7prof_hot_off)"
echo "markers: $M $HOT"
arm-linux-gnueabi-nm -n -C --defined-only "$O/skprof" > "$R/syms.txt"

# a scratch SHIP_HOME with the archives; settings/saves land there, not in $DATA
H=$R/home
mkdir -p "$H"
for f in mk64.o2r spaghetti.o2r; do
    [ -f "$DATA/$f" ] || { echo "missing $DATA/$f"; exit 1; }
    [ -f "$H/$f" ] || ln "$DATA/$f" "$H/$f" 2>/dev/null || cp "$DATA/$f" "$H/"
done
rm -f "$H/spaghettify.cfg.json"

cd "$H"
T0=$(date +%s)
SHIP_HOME=$H qemu-arm -cpu arm1136 \
    -plugin "$O/libe7insn.so,$M,$HOT,out=$R/insn.csv,icache=$IKB,dcache=$DKB" \
    "$O/skprof" "$FRAMES" "$R/frames.csv" "${SKPROF_SCRIPT:-demo}"
echo "qemu took $(( $(date +%s) - T0 ))s"
echo "==> $R/frames.csv $R/insn.csv"
