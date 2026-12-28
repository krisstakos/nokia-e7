#!/usr/bin/env bash
# Build secuistyle.dll (run inside the nokia-qt image: make shell, or docker run ... nokia-qt).
# SECUISTYLE_TEST=1: build for dev/lockprobe in the emulator only, never for a phone.
# Output: build/secuistyle/secuistyle.dll (uncompressed E32 image, for ROFS1 z:\sys\bin).
set -eu
src=$(cd "$(dirname "$0")" && pwd)
root=${SYMBIAN_ROOT:-/opt/symbian}
export PATH="$root/gcc/bin:$root/bin:$PATH"
export LD_LIBRARY_PATH="$root:${LD_LIBRARY_PATH:-}"
inc="$root/sdk/epoc32/include"
lib="$root/sdk/epoc32/release/armv5"
target=${1:-"$src/../../build/secuistyle"}
mkdir -p "$target"
cd "$target"
cc=arm-none-symbianelf-g++
gccdir=$(dirname "$("$cc" -print-libgcc-file-name)")
uid=0xe1a570c8
compile() { "$cc" -c -std=gnu++98 -Os -march=armv5t -mthumb -mthumb-interwork -msoft-float -nostdinc -ffunction-sections -fdata-sections \
    -Wno-deprecated -Wno-narrowing \
    -include "$inc/gcce/gcce.h" -include "$inc/variant/Symbian_OS.hrh" -I"$inc" -I"$inc/gcce" -I"$inc/variant" -I"$inc/platform" -I"$inc/mw" \
    -I"$inc/platform/mw" -I"$inc/icl" \
    -D__DLL__ -D__GCCE__ -D__SYMBIAN32__ -D__EPOC32__ -D__MARM__ -D__EABI__ \
    ${SECUISTYLE_TEST:+-DSECUISTYLE_TEST} \
    -D__MARM_ARMV5__ -D__SUPPORT_CPP_EXCEPTIONS__ -DUNICODE -D_UNICODE -D__S60_50__ -DSYMBIAN_ENABLE_SPLIT_HEADERS \
    "$@"; }
# dialogs of the wipe rows: secuistyle.rsc and the ids in secuistyle.rsg
arm-none-symbianelf-cpp -P -undef -nostdinc -I"$inc" -I"$inc/mw" -I"$inc/platform/mw" "$src/secuistyle.rss" secuistyle.rpp
"$root/eka2/bin/rcomp" -u -osecuistyle.rsc -hsecuistyle.rsg -ssecuistyle.rpp
compile -I. "$src/secuistyle.cpp" -o secuistyle.o
arm-none-symbianelf-ld --gc-sections --target1-abs --no-undefined --nostdlib --no-enum-size-warning \
    -Ttext 0x80000 -Tdata 0x400000 --shared --soname "secuistyle{000a0000}[${uid#0x}].dll" \
    --entry=_E32Dll -u _E32Dll -o secuistyle.sym secuistyle.o -L"$lib/udeb" -L"$lib/lib" -L"$gccdir" -L"$root/gcc/arm-none-symbianelf/lib" \
    -l:edll.lib -l:edllstub.lib -l:usrt2_2.lib \
    -l:euser.dso -l:efsrv.dso -l:hal.dso -l:ws32.dso -l:cone.dso -l:eikcore.dso -l:eikdlg.dso -l:eikcoctl.dso \
    -l:avkon.dso -l:aknskins.dso -l:fbscli.dso -l:bitgdi.dso -l:gdi.dso -l:centralrepository.dso \
    -l:imageconversion.dso -l:touchfeedback.dso -l:hash.dso -l:aknnotify.dso -l:bafl.dso -l:dfpaeabi.dso -l:drtaeabi.dso -l:scppnwdl.dso -lsupc++ -lgcc
printf 'EXPORTS\n\tSecUiStyleAttach @ 1 NONAME\n\tSecUiStyleDetach @ 2 NONAME\n\tSecUiStyleAttachScp @ 3 NONAME\n\tSecUiStyleAutolockHook @ 4 NONAME\n\tSecUiStyleVerifyHook @ 5 NONAME\n\tSecUiStyleGsRows @ 6 NONAME\n\tSecUiStyleGsSelect @ 7 NONAME\n\tSecUiStyleSmsArm @ 8 NONAME\n\tSecUiStyleSmsHook @ 9 NONAME\n' > secuistyle.def
# Same capabilities as SecUi.dll (All -TCB), so every process that loads SecUi can load us.
elf2e32 --version=10.0 --sid=$uid --uid1=0x10000079 --uid2=0x1000008d \
    --uid3=$uid --vid=0 --targettype=DLL --elfinput=secuistyle.sym --output=secuistyle.dll \
    --definput=secuistyle.def --linkas="secuistyle{000a0000}[${uid#0x}].dll" \
    --libpath="$lib/lib" --libpath="$lib/udeb" --fpu=softvfp --compressionmethod=none \
    --capability=All-TCB --dso=secuistyle.dso
echo "built $target/secuistyle.dll"

# duresswipe.exe: asks for the phone's own deep reset (wipe=real only).
wuid=0xe1a570cc
compile "$src/duresswipe.cpp" -o duresswipe.o
arm-none-symbianelf-ld --gc-sections --target1-abs --no-undefined --nostdlib --no-enum-size-warning \
    -Ttext 0x8000 -Tdata 0x400000 --soname "duresswipe{000a0000}[${wuid#0x}].exe" --shared \
    --entry=_E32Startup -u _E32Startup -o duresswipe.sym duresswipe.o -L"$lib/udeb" -L"$lib/lib" -L"$gccdir" -L"$root/gcc/arm-none-symbianelf/lib" \
    -l:eexe.lib -l:usrt2_2.lib -l:euser.dso -l:efsrv.dso -l:centralrepository.dso -l:dfpaeabi.dso -l:drtaeabi.dso -l:scppnwdl.dso -lsupc++ -lgcc
elf2e32 --version=10.0 --sid=$wuid --uid1=0x1000007a --uid2=0x100039ce --uid3=$wuid --vid=0 --targettype=EXE \
    --elfinput=duresswipe.sym --output=duresswipe.exe --linkas="duresswipe{000a0000}[${wuid#0x}].exe" \
    --libpath="$lib/lib" --libpath="$lib/udeb" --fpu=softvfp --compressionmethod=none --capability=All-TCB
echo "built $target/duresswipe.exe"
