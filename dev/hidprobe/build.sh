#!/usr/bin/env bash
set -eu
src=$(cd "$(dirname "$0")" && pwd)
root=${SYMBIAN_ROOT:-/opt/symbian}
export PATH="$root/gcc/bin:$root/bin:$PATH"
export LD_LIBRARY_PATH="$root:${LD_LIBRARY_PATH:-}"
inc="$root/sdk/epoc32/include"
lib="$root/sdk/epoc32/release/armv5"
target=${1:-"$src/../../build/hidprobe"}
mkdir -p "$target"
cd "$target"
cc=arm-none-symbianelf-g++
gccdir=$(dirname "$("$cc" -print-libgcc-file-name)")
"$cc" -c -std=gnu++98 -Os -march=armv5t -mthumb-interwork -msoft-float -nostdinc \
    -include "$inc/gcce/gcce.h" -I"$inc" -I"$inc/gcce" -I"$inc/variant" -I"$inc/platform" -I"$inc/mw" \
    -D__DLL__ -D__GCCE__ -D__SYMBIAN32__ -D__EPOC32__ -D__MARM__ -D__EABI__ \
    -D__MARM_ARMV5__ -D__SUPPORT_CPP_EXCEPTIONS__ -DUNICODE -D_UNICODE \
    "$src/probe.cpp" -o probe.o
arm-none-symbianelf-ld --target1-abs --no-undefined --nostdlib --no-enum-size-warning \
    -Ttext 0x80000 -Tdata 0x400000 --shared --soname 'e7hidprobe{00010000}[e1a57048].dll' \
    --entry=_E32Dll -u _E32Dll -o probe.sym probe.o -L"$lib/udeb" -L"$lib/lib" -L"$gccdir" \
    -l:edll.lib -l:usrt2_2.lib -l:efsrv.dso -l:euser.dso -l:dfpaeabi.dso -l:drtaeabi.dso -lgcc
printf 'EXPORTS\n\t_Z24ImplementationGroupProxyRi @ 1 NONAME\n' > probe.def
elf2e32 --version=1.0 --sid=0xe1a57048 --uid1=0x10000079 --uid2=0x10009d8d \
    --uid3=0xe1a57048 --targettype=DLL --elfinput=probe.sym --output=e7hidprobe.dll \
    --definput=probe.def --linkas='e7hidprobe{00010000}[e1a57048].dll' \
    --libpath="$lib/lib" --libpath="$lib/udeb" --fpu=softvfp --compressionmethod=none \
    --capability=ReadDeviceData+WriteDeviceData+SwEvent+NetworkServices+LocalServices+ReadUserData+WriteUserData+Location+UserEnvironment
cpp -P -I"$inc" "$src/e7hidprobe.rss" >probe.rpp
rcomp -u -sprobe.rpp -oe7hidprobe.rsc -ie7hidprobe.rss
cp "$src/probe.pkg" .
makesis probe.pkg unsigned.sis
signsis -s unsigned.sis e7hidprobe.sis "${SIS_CERT:-$root/qt/src/s60installs/selfsigned.cer}" "${SIS_KEY:-$root/qt/src/s60installs/selfsigned.key}"
