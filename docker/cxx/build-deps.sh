#!/bin/bash
# Third-party libraries libultraship expects from the system, cross-built as
# static libraries (with CMake package configs) into the C++ SDK prefix.
# Same versions LUS pins for its Android build.
#   build-deps.sh <prefix>     (inside the nokia-cxx build stage)
set -euo pipefail
PREFIX=$1
TC=$PREFIX/symbian-toolchain.cmake
E=/opt/symbian/sdk/epoc32
WORK=$(mktemp -d)
JOBS=${JOBS:-$(nproc)}

fetch() { # name url tag
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$3" "$2" "$WORK/$1"
}
build() { # name cmake-args...
    local n=$1; shift
    cmake -S "$WORK/$n" -B "$WORK/$n/_b" -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" -DBUILD_SHARED_LIBS=OFF "$@" > "$WORK/$n.cfg.log" 2>&1 \
        || { tail -30 "$WORK/$n.cfg.log"; exit 1; }
    cmake --build "$WORK/$n/_b" -j"$JOBS" > "$WORK/$n.build.log" 2>&1 \
        || { grep -m20 -A5 "error" "$WORK/$n.build.log"; exit 1; }
    cmake --install "$WORK/$n/_b" > /dev/null
    echo "built $n"
}

# Empty libc.a/libm.a/... so the "-lc", "-lpthread" etc. that CMake checks and
# projects add resolve; the symbols come from the Open C import libraries the
# toolchain links anyway (and qmake links by their .dso names).
for l in c m rt pthread dl; do ${SYM_AR:-/opt/symbian/gcc/bin/arm-none-symbianelf-ar} rc "$PREFIX/lib/lib$l.a"; done

fetch json      https://github.com/nlohmann/json.git     v3.12.0
fetch tinyxml2  https://github.com/leethomason/tinyxml2.git 11.0.0
fetch spdlog    https://github.com/gabime/spdlog.git     v1.16.0
fetch libzip    https://github.com/nih-at/libzip.git     v1.11.4
fetch sdl2      https://github.com/libsdl-org/SDL.git    release-2.32.10

build json -DJSON_BuildTests=OFF -DJSON_Install=ON
build tinyxml2 -Dtinyxml2_BUILD_TESTING=OFF
# spdlog: bundled fmt, no exceptions disabled (Symbian GCCE supports them)
build spdlog -DSPDLOG_BUILD_EXAMPLE=OFF -DSPDLOG_BUILD_TESTS=OFF -DSPDLOG_INSTALL=ON \
    -DSPDLOG_NO_TLS=ON -DSPDLOG_NO_THREAD_ID=ON
# libzip over Open C's zlib (libz.dso is linked by the app; here only the headers matter)
build libzip -DBUILD_TOOLS=OFF -DBUILD_REGRESS=OFF -DBUILD_OSSFUZZ=OFF -DBUILD_EXAMPLES=OFF -DBUILD_DOC=OFF \
    -DENABLE_COMMONCRYPTO=OFF -DENABLE_GNUTLS=OFF -DENABLE_MBEDTLS=OFF -DENABLE_OPENSSL=OFF \
    -DENABLE_WINDOWS_CRYPTO=OFF -DENABLE_BZIP2=OFF -DENABLE_LZMA=OFF -DENABLE_ZSTD=OFF \
    -DZLIB_INCLUDE_DIR=$E/include/stdapis -DZLIB_LIBRARY=$E/release/armv5/lib/libz.dso

# SDL2 as a "minimal UNIX": pthreads, timers, events, the game controller API
# (no devices) and dummy video/audio. The E7 frontend provides the real window,
# GL context, input and sound.
bash "$(dirname "$0")/patch-sdl2.sh" "$WORK/sdl2"
SDL_OFF="X11 WAYLAND KMSDRM OPENGL OPENGLES VULKAN RPI VIVANTE DIRECTFB METAL OFFSCREEN ALSA PULSEAUDIO
  PIPEWIRE JACK OSS SNDIO ESD ARTS NAS LIBSAMPLERATE DISKAUDIO HIDAPI LIBUDEV DBUS IBUS FCITX RPATH LOADSO
  SYSTEM_ICONV ICONV POWER VIRTUAL_JOYSTICK SHARED TEST"
build sdl2 -DUNIX=ON -DSDL_STATIC=ON -DSDL_DUMMYAUDIO=ON -DSDL_DUMMYVIDEO=ON \
    -DHAVE_SIGNAL_H=0 -DHAVE_SIGACTION=0 $(for o in $SDL_OFF; do echo -DSDL_$o=OFF; done)

# Ogg/Vorbis (SpaghettiKart's music)
fetch ogg       https://github.com/xiph/ogg.git          v1.3.5
fetch vorbis    https://github.com/xiph/vorbis.git       v1.3.7
build ogg -DINSTALL_DOCS=OFF -DBUILD_TESTING=OFF
build vorbis -DOGG_ROOT="$PREFIX" -DBUILD_TESTING=OFF

rm -rf "$WORK"
