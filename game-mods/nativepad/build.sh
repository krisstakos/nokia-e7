#!/bin/sh
# Build $dll.dll. Run inside the nokia-qt image: build.sh OUTDIR DLLNAME UID
set -eu
src=$(cd "$(dirname "$0")" && pwd); out=$1; root=/opt/symbian
export PATH="$root/gcc/bin:$root/eka2/bin:$PATH" LD_LIBRARY_PATH="$root:${LD_LIBRARY_PATH:-}"
inc=$root/sdk/epoc32/include; lib=$root/sdk/epoc32/release/armv5; dll=$2; uid=$3
g=$(dirname "$(arm-none-symbianelf-g++ -print-libgcc-file-name)"); name="$dll{000a0000}[${uid#0x}].dll"
mkdir -p "$out"; cd "$out"
arm-none-symbianelf-g++ -c -std=gnu++98 -Os -march=armv5t -mthumb -mthumb-interwork -msoft-float -nostdinc -Wall -Wno-deprecated \
  -Wno-ctor-dtor-privacy -Wno-class-memaccess -Wno-narrowing -Wno-unknown-pragmas -Wno-deprecated-copy \
  -include $inc/gcce/gcce.h -include $inc/variant/Symbian_OS.hrh -I$inc -I$inc/gcce -I$inc/variant -I$inc/platform -I$inc/mw -I$inc/platform/mw \
  -D__DLL__ -D__GCCE__ -D__SYMBIAN32__ -D__EPOC32__ -D__MARM__ -D__EABI__ -D__MARM_ARMV5__ -D__SUPPORT_CPP_EXCEPTIONS__ -DUNICODE -D_UNICODE \
  -D__S60_50__ -DSYMBIAN_ENABLE_SPLIT_HEADERS "$src/nativepad.cpp" -o nativepad.o
arm-none-symbianelf-ld --target1-abs --no-undefined --nostdlib --no-enum-size-warning -Ttext 0x80000 -Tdata 0x400000 --shared \
  --soname "$name" --entry=_E32Dll -u _E32Dll -o $dll.sym nativepad.o -L$lib/udeb -L$lib/lib -L$g -L$root/gcc/arm-none-symbianelf/lib \
  -l:edll.lib -l:edllstub.lib -l:usrt2_2.lib -l:euser.dso -l:efsrv.dso -l:cone.dso -l:ws32.dso -l:gdi.dso -l:remconinterfacebase.dso -l:hwrmlightclient.dso -l:esock.dso -l:bluetooth.dso \
  -l:dfpaeabi.dso -l:drtaeabi.dso -l:scppnwdl.dso -lsupc++ -lgcc
{ echo EXPORTS; for n in $(seq 1 21); do case $n in 9) f=PadOpenTargetL;; 21) f=PadNewL;; *) f=PadNone$n;; esac; echo "	$f @ $n NONAME"; done; } > $dll.def
elf2e32 --version=10.0 --sid=$uid --uid1=0x10000079 --uid2=0x1000008d --uid3=$uid --vid=0 --targettype=DLL --elfinput=$dll.sym \
  --output=$dll.dll --definput=$dll.def --linkas="$name" --libpath=$lib/lib --libpath=$lib/udeb --fpu=softvfp --compressionmethod=none \
  --dlldata --capability=${4:-LocalServices+ReadUserData+WriteUserData} --dso=$dll.dso
ls -l $dll.dll
