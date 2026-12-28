#!/bin/sh
# Runs mixer_test.c under qemu-arm (in the nokia-skprof image):
#   docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/Shipwright/e7/test/mixer_test.sh
set -e
S=/work/sources/Shipwright
O=/tmp/mixtest; mkdir -p $O
CC="arm-linux-gnueabi-gcc -O2 -march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char"
INC="-I$S/soh/soh -I$S/libultraship/include -I$S/e7/stubs -I$S/soh/include -ffunction-sections"
$CC $INC -DMIXER_TEST -c $S/soh/soh/mixer.c -o $O/a6.o
$CC $INC -DMIXER_NO_ARMV6 -c $S/soh/soh/mixer.c -o $O/ref.o
arm-linux-gnueabi-nm --defined-only -g $O/ref.o | awk '{print $3" ref_"$3}' > $O/syms
arm-linux-gnueabi-objcopy --redefine-syms=$O/syms $O/ref.o
$CC $INC -c $S/e7/test/mixer_test.c -o $O/t.o
$CC -static -Wl,--gc-sections $O/t.o $O/a6.o $O/ref.o -o $O/mixer_test
qemu-arm $O/mixer_test
