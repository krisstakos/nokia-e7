#!/bin/sh
# E7 workload profile of c1. Runs INSIDE nokia-sm64prof:
#
#   docker run --rm -v $PWD:/work nokia-sm64prof sh /work/sources/c1/prof/run.sh [frames]
#
# Builds the game for ARMv6+VFP (same code generation as the phone build) as a
# static headless Linux binary with counting GL stubs, runs it under
# qemu-arm -cpu arm1136 with the instruction/cache-counting plugin from the sm64
# profiler, and writes frames.csv + insn.csv to /work/build/c1prof/.
# Then: python3 sources/c1/prof/analyze.py build/c1prof
set -e
FRAMES=${1:-1800}
IKB=${2:-16}
DKB=${3:-16}
C1=/work/sources/c1
O=/work/build/c1prof
mkdir -p "$O/obj"
cd "$C1"

CFLAGS="-std=gnu11 -fplan9-extensions -O2 -fno-strict-aliasing -march=armv6 -mfpu=vfp \
  -mfloat-abi=softfp -marm -fsigned-char -DCFLAGS_GFX_SW_PERSP -DTARGET_SYMBIAN -DE7PROF ${EXTRA_CFLAGS} \
  -iquote src -Isrc/e7 -Iprof -w"
SRC="$(ls src/*.c src/e7/*.c) src/pc/math.c src/pc/time.c src/pc/gfx/soft.c src/pc/gfx/tex.c src/pc/sound/util.c"
OBJS=""
for f in $SRC; do OBJS="$OBJS $O/obj/$(echo $f | tr / _).o"; done   # not inside the pipe below
for f in $SRC; do
  echo "arm-linux-gnueabi-gcc $CFLAGS -Dmain=c1_main -c $f -o $O/obj/$(echo $f | tr / _).o"
done | xargs -P "$(nproc)" -I{} sh -c '{}'
arm-linux-gnueabi-gcc $CFLAGS -c prof/prof_host.c -o "$O/obj/prof_host.o"
arm-linux-gnueabi-gcc -static -o "$O/c1prof" $OBJS "$O/obj/prof_host.o" -lm

gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) \
    -o "$O/libe7insn.so" /work/sources/c1/prof/e7insn.c $(pkg-config --libs glib-2.0)

addr() { arm-linux-gnueabi-nm "$O/c1prof" | awk -v s="$1" '$3==s {print "0x"$1}'; }
M="m0=$(addr e7prof_mark_frame),m1=$(addr e7prof_mark_gl_begin),m2=$(addr e7prof_mark_pre_gfx)"
M="$M,m3=$(addr e7prof_mark_gfx_begin),m4=$(addr e7prof_mark_gfx_end)"
if [ -n "$LOADMARKS" ]; then
  i=5
  for n in ld0 ld1 ld2 ld3 ld4 ns0 ns1 ns2 ns3 tex0 tex1; do
    h=$(printf '%x' $i); M="$M,m$h=$(addr e7prof_mark_$n)"; i=$((i+1))
  done
fi
echo "markers: $M"

T0=$(date +%s)
qemu-arm -cpu arm1136 \
    -plugin "$O/libe7insn.so,$M,out=$O/insn.csv,icache=$IKB,dcache=$DKB" \
    "$O/c1prof" "$FRAMES" "$O/frames.csv" "$O/audio.raw"
echo "qemu took $(( $(date +%s) - T0 ))s"
echo "==> $O/frames.csv $O/insn.csv"
