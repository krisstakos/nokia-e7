#!/bin/sh
# E7 workload profile. Runs INSIDE nokia-skprof:
#   docker run --rm -e HOME=/tmp -e SM64PROF_HOT=1 -e SM64_DEMO=1 -v $PWD:/work nokia-skprof sh /work/games/sm64/prof/run.sh 700
# E7_RENDERER=0: the stock renderer (without its GL calls). SM64PROF_OUT: another
# output folder. Then analyze.py / hot.py on it.
#
#   run.sh [frames] [icache_kb] [dcache_kb]
#
# Output in /work/build/sm64prof/: frames.csv (GPU work, memory per frame)
# and insn.csv (instruction/cache counters at each frame-section marker).
set -e
FRAMES=${1:-3000}
IKB=${2:-16}
DKB=${3:-16}
# a copy of the tree with its own tools (the phone build's tools are for another libc)
SRC=/work/games/sm64/sm64ex
SM=/work/build/sm64prof2/tree
P=/work/games/sm64/prof
O=${SM64PROF_OUT:-/work/build/sm64prof}
mkdir -p "$O"

mkdir -p "$SM"
if [ -z "$SM64PROF_NOSYNC" ]; then
    if [ ! -d "$SM/tools" ]; then
        tar -C "$SRC" --exclude=./build --exclude=./.git -cf - . | tar -C "$SM" -xf -
        make -C "$SM/tools" clean >/dev/null && make -C "$SM/tools" >"$O/tools.log" 2>&1
    fi
    for d in src include Makefile; do cp -ru "$SRC/$d" "$SM/"; done
fi
NEW=${E7_RENDERER:-1}
LIB=$SM/build/us_e7prof$([ $NEW = 1 ] || echo old)/libsm64.a
make -C "$SM" -j"$(nproc)" TARGET_E7PROF=1 E7_RENDERER=$NEW VERSION=us >"$O/make.log" 2>&1 \
    || { tail -30 "$O/make.log"; exit 1; }

# same ARMv6+VFP code generation as the phone build; static for qemu-arm
STUBS=
if [ $NEW = 1 ]; then
    python3 /work/sources/SpaghettiKart/e7/prof/gen_gl_stubs.py /usr/include/GLES2/gl2.h > "$O/gl_stubs.c"
    STUBS="-DPROF_NEW $O/gl_stubs.c"
fi
arm-linux-gnueabi-gcc -O2 -march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char -w -idirafter /usr/include \
    -I"$SM/src/pc/e7" -o "$O/sm64prof" "$P/prof_host.c" $STUBS "$LIB" -lm -static

gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) \
    -o "$O/libe7insn.so" /work/sources/c1/prof/e7insn.c $(pkg-config --libs glib-2.0)

addr() { arm-linux-gnueabi-nm "$O/sm64prof" | awk -v s="$1" '$3==s {print "0x"$1}'; }
M="m0=$(addr e7prof_mark_frame),m1=$(addr e7prof_mark_gfx_begin),m2=$(addr e7prof_mark_gfx_end)"
M="$M,m3=$(addr e7prof_mark_audio_begin),m4=$(addr e7prof_mark_audio_end)"
echo "markers: $M"

arm-linux-gnueabi-nm -n -C --defined-only "$O/sm64prof" > "$O/syms.txt"

# SM64PROF_HOT=1: also count per function (hot.py)
HOT=
[ -z "$SM64PROF_HOT" ] || HOT=",hot=hot.csv"

cd "$O"
T0=$(date +%s)
qemu-arm -cpu arm1136 \
    -plugin "./libe7insn.so,$M,out=insn.csv,icache=$IKB,dcache=$DKB$HOT" \
    ./sm64prof "$FRAMES" frames.csv
echo "qemu took $(( $(date +%s) - T0 ))s"
echo "==> $O/frames.csv $O/insn.csv"
