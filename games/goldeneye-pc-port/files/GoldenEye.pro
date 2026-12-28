# GoldenEye 007 PC port for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# The game + port layer are built with the nokia-cxx toolchain into one
# archive, build/ge007-e7/libge007_e7.a (`make goldeneye-lib` in nokia-e7).
# This project is the Qt frontend around it: full-screen GLES2 surface and the
# main-thread frame loop. See e7/README.md.
#
# No ROM data is in the package: the ROM and the PC-made sidecars go to
# E:\data\GoldenEye on the phone.

TEMPLATE = app
TARGET   = GoldenEye
VERSION  = 4.7.21
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
DEFINES += E7_GE_VERSION=\\\"$$VERSION\\\"
QT      += opengl multimedia

SOURCES += e7/qt/main.cpp e7/qt/e7_condvar.cpp
HEADERS += e7/e7_frontend.h e7/e7_fastlock.h $$PWD/../../common/gamevolume/gamevolume.h
INCLUDEPATH += $$PWD/../../common/gamevolume
# phone vibration = player 1's Rumble Pak (port/src/input.c); nokia-e7's shared module
include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

GE_LIBDIR = $$PWD/../../build/ge007-e7
GE_LIB    = $$GE_LIBDIR/libge007_e7.a
CXXR      = /opt/symbian/cxx
INCLUDEPATH += $$CXXR/include/SDL2
!exists($$GE_LIB):warning("$$GE_LIB missing: run `make goldeneye-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>: search path + file name
LIBS += -L$$GE_LIBDIR libge007_e7.a \
        -L$$CXXR/lib libSDL2.a libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$GE_LIB

symbian {
    TARGET.UID3          = 0xE1A57070
    DEPLOYMENT.display_name = "GoldenEye 007"
    ICON                 = appicon.svg
    TARGET.CAPABILITY    = LocalServices NetworkServices
    # ROM image + sidecars and the 8 MB arena live in their own chunk
    # (e7/e7_mem.cpp); the heap holds fast3d's texture cache, Qt and the game's
    # host-side buffers. The E7 has 256 MB.
    TARGET.EPOCHEAPSIZE  = 0x400000 0x6000000
    TARGET.EPOCSTACKSIZE = 0x14000

    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor -llibz -llibpthread -llibm -llibc -llibdl
    LIBS += -lremconcoreapi -lremconinterfacebase   # volume keys (common/gamevolume)

    # Qt's default -Tdata 0x400000 would overlap a large .text. Every
    # pthread_create gets a 256 KB stack (e7/e7_threads.c), condition
    # variables go through e7/qt/e7_condvar.cpp (Open C's timed waits corrupt
    # their waiter queue; the game's VI tick thread waits with a timeout), and
    # SDL's queued-audio calls go to the QAudioOutput sink (e7/e7_audio.c).
    # SDL's game controller calls go to the pads attached through e7/e7_pad.h
    # (the phone's SDL has no joystick driver).
    # The link goes through e7/ld_noabs.py: it drops the relocations against
    # the absolute cart/DRAM symbols, which elf2e32 would write as reserved
    # type-0 E32 relocations that make the phone refuse to start the exe.
    QMAKE_LINK = python3 $$PWD/e7/ld_noabs.py $$QMAKE_LINK
    QMAKE_GoldenEye_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000 --wrap=pthread_create \
        --wrap=pthread_cond_init --wrap=pthread_cond_destroy --wrap=pthread_cond_wait \
        --wrap=pthread_cond_timedwait --wrap=pthread_cond_signal --wrap=pthread_cond_broadcast \
        --wrap=SDL_InitSubSystem --wrap=SDL_WasInit --wrap=SDL_GetCurrentAudioDriver \
        --wrap=SDL_GetNumAudioDevices --wrap=SDL_GetAudioDeviceName --wrap=SDL_OpenAudioDevice \
        --wrap=SDL_PauseAudioDevice --wrap=SDL_CloseAudioDevice --wrap=SDL_QueueAudio \
        --wrap=SDL_GetQueuedAudioSize \
        --wrap=SDL_NumJoysticks --wrap=SDL_IsGameController --wrap=SDL_JoystickGetDeviceInstanceID \
        --wrap=SDL_GameControllerOpen --wrap=SDL_GameControllerClose --wrap=SDL_GameControllerGetAttached \
        --wrap=SDL_GameControllerGetJoystick --wrap=SDL_JoystickInstanceID --wrap=SDL_GameControllerGetAxis \
        --wrap=SDL_GameControllerGetButton --wrap=SDL_GameControllerGetType --wrap=SDL_GameControllerName \
        --wrap=SDL_GameControllerRumble --wrap=SDL_GameControllerHasRumble --wrap=SDL_GameControllerSetPlayerIndex \
        --wrap=SDL_AtomicLock --wrap=symcxx_clock_gettime --wrap=_ZN9__gnu_cxx18__exchange_and_addEPVii \
        --wrap=_ZN9__gnu_cxx12__atomic_addEPVii \
        --wrap=sinf --wrap=cosf --wrap=sqrtf --wrap=sqrt

    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
