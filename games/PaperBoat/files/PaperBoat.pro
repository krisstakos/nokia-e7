# PaperBoat (Paper Mario 64 PC port, libultraship) for the Nokia E7.
#
# The game and libultraship are built with the nokia-cxx toolchain into one
# archive, build/paperboat-e7/libpaperboat_e7.a (`make paperboat-lib`).
# This project is the Qt frontend: fullscreen GLES2 surface, touch + QWERTY
# input, QAudioOutput, HDMI TV-out handling.
#
# No ROM data is in the package: pm64.o2r is made on a PC from your own ROM
# and copied to E:\data\PaperBoat (see e7/README.md). paperboat.o2r (the
# port's own fonts and shaders) is installed with the app.

TEMPLATE = app
TARGET   = PaperBoat
VERSION  = 4.7.12
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia

SOURCES += e7/qt/main.cpp e7/qt/e7_condvar.cpp
HEADERS += e7/e7_frontend.h

PB_LIBDIR = $$PWD/../../build/paperboat-e7
PB_LIB    = $$PB_LIBDIR/libpaperboat_e7.a
CXXR      = /opt/symbian/cxx
!exists($$PB_LIB):warning("$$PB_LIB missing: run `make paperboat-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>: search path + file name
LIBS += -L$$PB_LIBDIR libpaperboat_e7.a \
        -L$$CXXR/lib libtinyxml2.a libspdlog.a libzip.a libSDL2.a libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$PB_LIB

include(../../common/e7vibra/e7vibra.pri)

symbian {
    INCLUDEPATH += $$PWD/external/libultraship/include
    HEADERS += ../../common/e7pad/e7pad_n64.h
    TARGET.UID3          = 0xE1A57031
    # launcher caption; the binary, UID and data folder keep the old name
    DEPLOYMENT.display_name = "Paper Mario"
    ICON                 = e7/paperboat.svg
    TARGET.CAPABILITY    = LocalServices NetworkServices
    # textures, the o2r index and the game's pools; the E7 has 256 MB
    TARGET.EPOCHEAPSIZE  = 0x400000 0x8000000
    # the render/service loop runs on the main thread
    TARGET.EPOCSTACKSIZE = 0x14000

    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor -llibz -llibpthread -llibm -llibc -llibdl

    # several MB of code: Qt's default -Tdata 0x400000 would overlap .text
    QMAKE_PaperBoat_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000 --wrap=osContGetReadData --wrap=pthread_create \
        --wrap=pthread_cond_init --wrap=pthread_cond_destroy --wrap=pthread_cond_wait \
        --wrap=pthread_cond_timedwait --wrap=pthread_cond_signal --wrap=pthread_cond_broadcast

    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    # the port's own archive (no game data) into the app's private folder;
    # the frontend copies it next to pm64.o2r
    port_o2r.sources = $$PB_LIBDIR/paperboat.o2r
    port_o2r.path    = .
    DEPLOYMENT += port_o2r

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
