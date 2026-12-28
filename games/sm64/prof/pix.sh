#!/bin/sh
# Pictures of the E7 renderer against the stock one. Runs INSIDE nokia-skprof:
#   docker run --rm -e HOME=/tmp -v $PWD:/work nokia-skprof sh /work/games/sm64/prof/pix.sh [first last step]
# One run per demo and renderer, all at the same time; then pixdiff.py on build/sm64pix.
set -e
FIRST=${1:-150}; LAST=${2:-750}; STEP=${3:-20}
SRC=/work/games/sm64/sm64ex; SM=/work/build/sm64prof2/tree; P=/work/games/sm64/prof; O=/work/build/sm64pix
mkdir -p "$O"
for d in src include Makefile; do cp -ru "$SRC/$d" "$SM/"; done
for r in 0 1; do
    make -C "$SM" -j"$(nproc)" TARGET_E7PROF=1 E7PROF_HOST=1 E7_RENDERER=$r VERSION=us >"$O/make$r.log" 2>&1 || { grep -A5 "error" "$O/make$r.log" | head -40; exit 1; }
    gcc -O2 -w -I"$SM/src/pc/e7" -o "$O/pix$r" "$P/pix_host.c" "$SM/build/us_e7profhost$([ $r = 1 ] || echo old)/libsm64.a" -lEGL -lGLESv2 -lm
done
export LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=1
for k in ${DEMOS:-0 1 2 3 4 5}; do for r in 0 1; do
    SM64_DEMO=$k SM64_OVERLAY=${OVERLAY:-0} SM64_TOUCH=${TOUCH:-0} "$O/pix$r" $FIRST $LAST $STEP "$O/d$k-r$r.raw" >"$O/d$k-r$r.txt" 2>&1 &
done; done
wait
