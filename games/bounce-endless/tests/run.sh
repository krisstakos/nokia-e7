#!/bin/bash
# Builds the game for ARM Linux and runs it under qemu: tests/run.sh OUTDIR FRAMES [events]
set -e
app=$(cd "$(dirname "$0")/.." && pwd); out=$(mkdir -p "$1" && cd "$1" && pwd); shift
docker run --rm -e CF -e BB_LIMIT -e BB_STATE -e BB_MENU -e BB_SEED -e BB_FIRST --name bounce-test-$$ --memory 4g -v "$app:/app:ro" -v "$out:/out" nokia-sm64prof bash -c '
set -e; cd /out; mkdir -p obj save
if [ ! -f obj/blob.o ] || [ /app/tools/convert.py -nt obj/blob.o ]; then
  python3 -I /app/tools/convert.py /app/original obj/blob.S; arm-linux-gnueabi-gcc -c -march=armv6 -mfpu=vfp -mfloat-abi=softfp obj/blob.S -o obj/blob.o; fi
F="-O2 -g -Wall -Wextra -march=armv6 -mtune=arm1136j-s -marm -mfpu=vfp -mfloat-abi=softfp -fno-strict-aliasing -D_GNU_SOURCE $CF"
for f in src/imports.S src/platform.c src/hooks.c src/endless.c src/draw.c tests/soft.c tests/main.c; do arm-linux-gnueabi-gcc $F -c /app/$f -o obj/$(basename $f).o & p="$p $!"; done
for i in $p; do wait $i; done
arm-linux-gnueabi-gcc -static -no-pie -Wl,-z,noexecstack obj/*.o -lm -o bounce-test 2>&1 | head -60
[ out.pak -nt /app/tools/pack.py -a -z "$(find /app/data -newer out.pak)" ] || python3 -I /app/tools/pack.py /app/data out.pak; timeout ${BB_LIMIT:-100} /opt/qemu/bin/qemu-arm ./bounce-test out.pak /out/save /out "$@"
' x "$@"
