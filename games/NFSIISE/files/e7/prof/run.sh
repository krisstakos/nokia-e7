#!/bin/sh
# E7 workload profile of NFSIISE. Runs INSIDE nokia-skprof:
#
#   docker run --rm -v $PWD:/work nokia-skprof sh /work/sources/NFSIISE/e7/prof/run.sh [race frames] [frame ms] [tag]
#
# Builds the game side exactly as e7/Makefile.symbian does (same GCC 14, same
# ARMv6+VFP flags, the optimize.py translation) as a static headless Linux binary
# with counting GL functions (prof_host.cpp), runs a scripted single race under
# qemu-arm -cpu arm1136 with the instruction/cache counting plugin (e7insn.c,
# summed over all threads at each frame) and writes frames.csv + insn.csv +
# hot.csv to /work/build/nfs2prof/<tag>/. Then: python3 sources/NFSIISE/e7/prof/analyze.py
#
# frame ms: virtual time per frame. 33.3 = the phone at 30 fps (2 game ticks per
# frame), 16.7 = 60 fps (1 tick). Game data: build/hostdata-wide (your own copy).
set -e
FRAMES=${1:-600}
FMS=${2:-33.333}
TAG=${3:-fps30}
P=/work/sources/NFSIISE/e7/prof
E7=/work/sources/NFSIISE/e7
S=/work/sources/NFSIISE/src
# NFSPROF_OUT: another build/output dir (variants can run in parallel); NFSPROF_TOPT: extra
# flags for the translation only (e.g. -Os)
O=${NFSPROF_OUT:-/work/build/nfs2prof}
TOPT=${NFSPROF_TOPT:-}
DATA=${NFSPROF_DATA:-/work/build/hostdata-wide}
SK=/work/build/skprof
mkdir -p "$O/obj"
[ -f "$SK/prefix/.done" ] || bash /work/sources/SpaghettiKart/e7/prof/build-deps.sh
ARCH="-O2 -march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char"
# NFSPROF_GL=atlas: the host's atlas renderer; default: the phone's (Makefile.symbian COPT)
if [ "${NFSPROF_GL:-e7}" = atlas ]; then GLDEF=-DGLIDE_BATCHING; else GLDEF=-DGLIDE_NO_TEXTURE_ATLAS; fi
OPT="$ARCH -DNDEBUG -fno-strict-aliasing -fwrapv -w $GLDEF -DNFS_CPP -DGLES2 ${NFSPROF_COPT:-}"
INC="-I$E7 -I$S -I$SK/prefix/include"
CC=arm-linux-gnueabi-gcc
CXX=arm-linux-gnueabi-g++
T=${NFSPROF_T:-/work/build/nfs2se-e7/NFS2SE_e7.cpp}
[ -f "$T" ] || { echo "missing $T: make -C sources/NFSIISE/e7 -f Makefile.symbian first"; exit 1; }
if [ ! -f "$O/obj/NFS2SE.o" ] || [ "$T" -nt "$O/obj/NFS2SE.o" ] || [ "$TOPT" != "$(cat "$O/obj/topt" 2>/dev/null)" ]; then
    echo "compiling the translation (a few minutes)"
    # the game's 60 Hz tick counter for prof_host.cpp's frames.csv
    { cat "$T"; printf '\nextern "C" const volatile int32_t *e7prof_game_ticks(void) { return (const volatile int32_t *)dword_5637F0; }\nextern "C" void *e7prof_mem(int which, unsigned *size) { if (which) { *size = sizeof _data; return (void *)&_data; } *size = sizeof _bss; return (void *)&_bss; }\n'; } > "$O/NFS2SE_prof.cpp"
    $CXX -std=gnu++14 $OPT -fno-rtti -fno-exceptions -Wno-narrowing $TOPT $INC -c "$O/NFS2SE_prof.cpp" -o "$O/obj/NFS2SE.o"
    echo "$TOPT" > "$O/obj/topt"
fi
rm -f "$O/obj/gl_stubs.o"
for f in DInput EAcsnd FetchTrackRecords Glide2x Kernel32 Timer User32 WinMM Wrapper Wsock32; do
    X=""; [ $f = Wrapper ] && X="-Dmain=nfs_main"
    $CC -std=gnu89 $OPT $X -Wno-int-conversion -Wno-incompatible-pointer-types $INC -c "$S/$f.c" -o "$O/obj/$f.o" &
done
for f in sdl_e7 e7_threads; do
    $CC -std=gnu89 $OPT $INC -c "$E7/$f.c" -o "$O/obj/$f.o" &
done
python3 /work/sources/SpaghettiKart/e7/prof/gen_gl_stubs.py /usr/include/GLES2/gl2.h /usr/include/GLES2/gl2ext.h | sed -e 's/gl_calls++;/gl_count(__func__);/' -e 's/^extern unsigned long gl_calls;/void gl_count(const char *);/' > "$O/gl_stubs.c"
$CC $ARCH -std=gnu2x -w -c "$O/gl_stubs.c" -o "$O/obj/gl_stubs.o" &
$CXX $ARCH -O2 -std=gnu++17 -w $INC -c "$P/prof_host.cpp" -o "$O/obj/prof_host.o" &
wait
W=""
for s in pthread_create SDL_Init SDL_InitSubSystem SDL_GL_SetAttribute SDL_CreateWindow SDL_DestroyWindow \
    SDL_GetWindowSize SDL_GL_GetDrawableSize SDL_SetWindowFullscreen SDL_GetWindowFlags SDL_SetWindowIcon \
    SDL_ShowCursor SDL_WarpMouseInWindow SDL_GetTouchDeviceType SDL_GetMouseState SDL_GetRelativeMouseState \
    SDL_GL_CreateContext SDL_GL_DeleteContext SDL_GL_SetSwapInterval SDL_GL_SwapWindow SDL_GL_GetProcAddress \
    glViewport glScissor glGetIntegerv SDL_ShowSimpleMessageBox SDL_ShowMessageBox \
    SDL_OpenAudioDevice SDL_PauseAudioDevice SDL_CloseAudioDevice \
    SDL_NumJoysticks SDL_JoystickNameForIndex SDL_JoystickPathForIndex SDL_JoystickOpen SDL_JoystickClose \
    SDL_JoystickGetAttached SDL_JoystickName SDL_JoystickNumAxes SDL_JoystickNumButtons SDL_JoystickNumHats \
    SDL_JoystickGetAxis SDL_JoystickGetButton SDL_JoystickGetHat SDL_JoystickUpdate SDL_JoystickEventState \
    SDL_JoystickGetType SDL_JoystickHasRumble SDL_JoystickRumble SDL_NumHaptics SDL_HapticOpenFromJoystick \
    SDL_HapticOpen SDL_HapticOpened SDL_HapticName SDL_HapticClose \
    SDL_GetTicks SDL_Delay SDL_AddTimer SDL_RemoveTimer SDL_WaitEventTimeout nfs_idle; do
    W="$W -Wl,--wrap=$s"
done
$CXX -static -o "$O/nfs2prof" "$O"/obj/*.o -Wl,--start-group $SK/prefix/lib/libSDL2.a -Wl,--end-group \
    $W -lpthread -lm -ldl >"$O/link.log" 2>&1 \
    || { grep -o "undefined reference to \`[^']*'\|multiple definition of \`[^']*'" "$O/link.log" | sort -u | head -40; tail -5 "$O/link.log"; exit 1; }
gcc -O2 -shared -fPIC -I/opt/qemu/include $(pkg-config --cflags glib-2.0) \
    -o "$O/libe7insn.so" "$P/e7insn.c" $(pkg-config --libs glib-2.0)
R=$O/$TAG
mkdir -p "$R"
addr() { arm-linux-gnueabi-nm "$O/nfs2prof" | awk -v s="$1" '$3==s {print "0x"$1}'; }
M="m0=$(addr e7prof_mark_frame)"
HOT="hot=$R/hot.csv,hoton=$(addr e7prof_hot_on),hotoff=$(addr e7prof_hot_off)"
[ -n "$HOTALL" ] && HOT="hot=$R/hot.csv"
arm-linux-gnueabi-nm -n -C --defined-only "$O/nfs2prof" > "$O/syms.txt"
cp "$O/syms.txt" "$R/syms.txt"
# a scratch copy of the data folder: the game writes its settings and records there
H=$R/home
rm -rf "$H"; mkdir -p "$H"
for f in "$DATA"/*; do cp -as "$(readlink -f "$f")" "$H/$(basename "$f")" 2>/dev/null || cp -r "$f" "$H/"; done
rm -f "$H/nfs2se.conf"; cp "$DATA/nfs2se.conf" "$H/"
cd "$H"
T0=$(date +%s)
NFS_PAUSE_DUMP=$NFS_PAUSE_DUMP NFS_PAUSE_KEYS=$NFS_PAUSE_KEYS NFS_PAUSE_AT=$NFS_PAUSE_AT NFS_JOY=$NFS_JOY NFS_DRIFT=$NFS_DRIFT NFS_STOP_AT=$NFS_STOP_AT NFS_KEYS=$NFS_KEYS NFS_DEBUG=$NFS_DEBUG SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy qemu-arm -cpu arm1136 \
    -plugin "$O/libe7insn.so,$M,$HOT,sum=1,out=$R/insn.csv,icache=16,dcache=16" \
    "$O/nfs2prof" "$FRAMES" "$R/frames.csv" "$FMS"
echo "qemu took $(( $(date +%s) - T0 ))s"
echo "==> $R/frames.csv $R/insn.csv $R/hot.csv"
