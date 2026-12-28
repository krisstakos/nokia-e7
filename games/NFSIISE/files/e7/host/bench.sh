#!/bin/sh
# Race benchmark of the host reference build: menus -> single race, gas held, then the game
# clock is sped up (bench.so) so the game never waits; prints the frame rate of the game code.
#   bench.sh [GAME] [OUTDIR]   (inside nfs2-host32; GALLIUM_NOOP=1 for CPU-only numbers)
GAME=${1:-/work/build/nfs2se-host/nfs2se}; OUT=${2:-/work/build/hostrun}
H=/work/sources/NFSIISE/e7/host
gcc -m32 -shared -fPIC -O2 $H/bench.c -o /tmp/bench.so -ldl -lpthread || exit 1
rm -rf "$OUT"
GAME=$GAME PRELOAD=/tmp/bench.so BENCH_SPEED=${BENCH_SPEED:-8} $H/run.sh /work/build/hostdata "$OUT" \
	R: d:Up w:4 s:race f: w:10 s:fast
grep bench "$OUT/game.log" | tail -4
