#!/bin/sh
# E7 workload profile of c2c. Runs INSIDE nokia-skprof, from the nokia-e7 root:
#
#   docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/c2c/e7/prof/run.sh DISC [frames] [pad script]
#
# DISC is a path under /work (e.g. /work/sources/c2c/c2c.cue). Builds the ARM
# profiling binary (e7/host, ARM=1 PROF=1: the phone's code generation and the
# gpu_unai/dfsound assembly), runs it under qemu-arm -cpu arm1136 with the
# counting plugin from sources/c1/prof (ARM1136 16K/16K L1 simulation), and writes
# to /work/build/c2cprof/:
#   insn.csv  counters at every marker (frame / gpu begin,end / spu begin,end)
#   hot.csv   per translated block counts, syms.txt: symbols for hot.py
#   f*.ppm    screenshots every C2C_SHOT_EVERY frames (default 250)
# Then: python3 sources/c2c/e7/prof/analyze.py build/c2cprof
#       python3 sources/c2c/e7/prof/hot.py build/c2cprof
set -e
DISC=${1:?usage: run.sh DISC [frames] [pad script]}
FRAMES=${2:-1500}
PAD=${3:-}
O=/work/build/c2cprof
H=/work/sources/c2c/e7/host
mkdir -p "$O"

make -C "$H" ARM=1 PROF=1 -j"$(nproc)" >/dev/null
BIN="$H/build-arm-prof/c2c-host"

gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) \
    -o "$O/libe7insn.so" /work/sources/c1/prof/e7insn.c $(pkg-config --libs glib-2.0)

addr() { arm-linux-gnueabi-nm "$BIN" | awk -v s="$1" '$3==s {print "0x"$1}'; }
M="m0=$(addr e7prof_mark_frame),m1=$(addr e7prof_mark_gpu_begin),m2=$(addr e7prof_mark_gpu_end)"
M="$M,m3=$(addr e7prof_mark_spu_begin),m4=$(addr e7prof_mark_spu_end)"
echo "markers: $M"
arm-linux-gnueabi-nm -n -C --defined-only "$BIN" > "$O/syms.txt"

rm -f "$O"/f*.ppm
T0=$(date +%s)
C2C_SHOT_EVERY=${C2C_SHOT_EVERY:-250} \
qemu-arm -cpu arm1136 \
    -plugin "$O/libe7insn.so,$M,out=$O/insn.csv,icache=16,dcache=16,hot=$O/hot.csv" \
    "$BIN" "$DISC" "$FRAMES" "$O" "$PAD"
echo "qemu took $(( $(date +%s) - T0 ))s"
echo "==> $O/insn.csv $O/hot.csv"
