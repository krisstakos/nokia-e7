#!/bin/sh
# E7 workload profile of GoldenEye 007. Runs INSIDE nokia-skprof (nokia-e7):
#
#   docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/goldeneye-pc-port/e7/prof/run.sh [stage frames]
#
# Builds the game + port layer (e7/CMakeLists.txt with E7PROF=ON) for ARMv6 +
# VFP, the phone's code generation, as a static headless Linux binary with
# counting GL stubs (prof_host.cpp), runs it under qemu-arm -cpu arm1136 with
# the instruction/cache-counting plugin (sources/c1/prof/e7insn.c) and writes
# frames.csv + insn.csv to /work/build/geprof/. Then:
#   python3 sources/goldeneye-pc-port/e7/prof/analyze.py build/geprof [--hot]
#
# GEPROF_STACK=bytes: the main thread's stack size (qemu -s): the phone
# gives the Qt main thread 80 KB (EPOCSTACKSIZE), part of it Qt's own.
#
# GEPROF_PADS=n attaches n idle pads (e7/e7_pad.h) and GEPROF_MP=1 plays a
# split-screen match (default options: Temple; with one pad the keyboard is
# P1, with 2+ the pads are P1..PN) instead of Dam.
#
# Game data: the ROM + *-ilp32 sidecars from GEPROF_DATA (default: the
# emulator's E:\data\GoldenEye), made from your own ROM; nothing is downloaded.
# SDL2 + zlib for armel come from the SpaghettiKart profile prefix
# (sources/SpaghettiKart/e7/prof/build-deps.sh builds it when missing).
set -e
FRAMES=${1:-600}
IKB=${2:-16}
DKB=${3:-16}
GE=/work/sources/goldeneye-pc-port
P=$GE/e7/prof
O=/work/build/geprof
DATA=${GEPROF_DATA:-/work/.eka/data/drives/e/data/GoldenEye}
X=/work/build/skprof/prefix
mkdir -p "$O"

[ -f "$X/.done" ] || bash /work/sources/SpaghettiKart/e7/prof/build-deps.sh

# the GL headers the port and the stubs compile against (glibc's, no X11)
mkdir -p "$O/glinc"
for d in GLES2 EGL KHR; do ln -sfn /usr/include/$d "$O/glinc/$d"; done
GLDEFS="-I$O/glinc -DEGL_NO_X11 -DMESA_EGL_NO_X11_HEADERS"
# the phone's arch flags (e7/ge-cc), passed explicitly: a -DCMAKE_C_FLAGS on
# the command line replaces the toolchain file's CMAKE_C_FLAGS_INIT, and the
# game then compiles soft-float (every float op an __aeabi_* call)
ARCH="-march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char"

cmake -S $GE/e7 -B "$O/game" -DCMAKE_TOOLCHAIN_FILE="$P/armel-toolchain.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DE7PROF=ON \
    -DSTDAPIS=/usr/arm-linux-gnueabi/include \
    -DE7_HOST_STDDEF_H="$(arm-linux-gnueabi-gcc -print-file-name=include/stddef.h)" \
    -DE7_ZLIB_H=$X/include/zlib.h -DE7_SDL2_INCLUDE=$X/include/SDL2 \
    -DCMAKE_C_FLAGS="$ARCH -g $GLDEFS" -DCMAKE_CXX_FLAGS="$ARCH -g $GLDEFS" >"$O/cfg.log" 2>&1 \
    || { grep -A8 "CMake Error" "$O/cfg.log" | head -40; exit 1; }
grep -q "^CMAKE_C_FLAGS:STRING=.*-mfpu=vfp" "$O/game/CMakeCache.txt" || { echo "VFP flags missing from the game build"; exit 1; }
cmake --build "$O/game" -j"$(nproc)" >"$O/build.log" 2>&1 \
    || { grep -E "error|Error" "$O/build.log" | sort -u | head -40; exit 1; }

ARCH="-O2 $ARCH"
python3 /work/sources/SpaghettiKart/e7/prof/gen_gl_stubs.py /usr/include/GLES2/gl2.h /usr/include/GLES2/gl2ext.h > "$O/gl_stubs.c"
arm-linux-gnueabi-gcc $ARCH -std=gnu2x -w -I"$O/glinc" -c "$O/gl_stubs.c" -o "$O/gl_stubs.o"
arm-linux-gnueabi-g++ $ARCH -std=c++20 $GLDEFS -I$GE/e7 -I$X/include/SDL2 -c "$P/prof_host.cpp" -o "$O/prof_host.o"
WRAP="-Wl,--wrap=pthread_create"
for f in SDL_InitSubSystem SDL_WasInit SDL_GetCurrentAudioDriver SDL_GetNumAudioDevices \
         SDL_GetAudioDeviceName SDL_OpenAudioDevice SDL_PauseAudioDevice SDL_CloseAudioDevice \
         SDL_QueueAudio SDL_GetQueuedAudioSize \
         SDL_NumJoysticks SDL_IsGameController SDL_JoystickGetDeviceInstanceID SDL_GameControllerOpen SDL_GameControllerClose \
         SDL_GameControllerGetAttached SDL_GameControllerGetJoystick SDL_JoystickInstanceID SDL_GameControllerGetAxis SDL_GameControllerGetButton \
         SDL_GameControllerGetType SDL_GameControllerName SDL_GameControllerRumble SDL_GameControllerHasRumble SDL_GameControllerSetPlayerIndex; do WRAP="$WRAP -Wl,--wrap=$f"; done
arm-linux-gnueabi-g++ -static -o "$O/geprof" "$O/prof_host.o" "$O/gl_stubs.o" \
    -Wl,--start-group "$O/game/libge007_e7.a" $X/lib/libSDL2.a $X/lib/libzlibstatic.a -Wl,--end-group \
    $WRAP -latomic -lpthread -lm -ldl >"$O/link.log" 2>&1 \
    || { grep -o "undefined reference to \`[^']*'" "$O/link.log" | sort -u | head -40; tail -5 "$O/link.log"; exit 1; }

gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) \
    -o "$O/libe7insn.so" /work/sources/c1/prof/e7insn.c $(pkg-config --libs glib-2.0)

R=$O${GEPROF_TAG:+/run-$GEPROF_TAG}
mkdir -p "$R"
addr() { arm-linux-gnueabi-nm "$O/geprof" | awk -v s="$1" '$3==s {print "0x"$1}'; }
M="m0=$(addr e7prof_mark_render_begin),m1=$(addr e7prof_mark_render_end),m2=$(addr e7prof_mark_present)"
M="$M,m3=$(addr e7prof_mark_stage),m4=$(addr e7prof_mark_done),m5=$(addr dynGetMasterDisplayList)"
M="$M,m6=$(addr audioSetNextBuffer),m7=$(addr osSpTaskStartGo),m8=$(addr __scHandleRetrace)"
echo "markers: $M"
case "$M" in *=,*|*=) echo "a marker symbol is missing"; exit 1 ;; esac
arm-linux-gnueabi-nm -n -C --defined-only "$O/geprof" > "$R/syms.txt"

# a scratch home with the game data; ini, saves and the log land there
H=$R/home
rm -rf "$H"; mkdir -p "$H"
ls "$DATA"/*.z64 >/dev/null 2>&1 || { echo "no ROM in $DATA"; exit 1; }
for f in "$DATA"/*.z64 "$DATA"/*-ilp32; do ln -s "$f" "$H/"; done
[ -z "$GEPROF_INI" ] || cp "$GEPROF_INI" "$H/ge007.ini"

# GEPROF_ON="nobatch.on ...": switch files (e7/README.md)
for f in $GEPROF_ON; do : > "$H/$f"; done

cd "$H"
# GEPROF_HOT=1: also count per translated block in the level window (from the
# stage marker to the end; all threads) -> hot.csv for analyze.py --hot
HOT=
[ -z "$GEPROF_HOT" ] || HOT=",hot=$R/hot.csv,hoton=$(addr e7prof_mark_stage),hotoff=$(addr e7prof_mark_done)"
T0=$(date +%s)
qemu-arm ${GEPROF_STACK:+-s $GEPROF_STACK} -cpu arm1136 -plugin "$O/libe7insn.so,$M,out=$R/insn.csv,icache=$IKB,dcache=$DKB$HOT" \
    "$O/geprof" "$FRAMES" "$R/frames.csv" || echo "geprof exited $?"
echo "qemu took $(( $(date +%s) - T0 ))s"
echo "==> $R/frames.csv $R/insn.csv (log: $H/ge007.log)"
