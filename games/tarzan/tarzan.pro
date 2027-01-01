# Disney's Tarzan (N64) for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# `make tarzan` turns your own ROM into C (tools/recomp.py), builds it with the runtime in rt/ into
# build/tarzan/e7/libtarzan.a (Makefile.symbian), then this Qt frontend and the .sis.
# The package holds the game's recompiled program: keep it to yourself, like the ROM.

TEMPLATE = app
TARGET   = tarzan
VERSION  = 1.0.1
DEFINES += TARZAN_VERSION=\\\"$$VERSION\\\" E7PAD_GAME_BUILD
QT      += opengl multimedia
CONFIG  -= qt_quick

SOURCES += qt/main.cpp
HEADERS += rt/tarzan.h rt/gfx.h $$PWD/../../common/gamevolume/gamevolume.h $$PWD/../../common/e7input/e7input.h
INCLUDEPATH += rt $$PWD/../../common/gamevolume $$PWD/../../common/e7input

TZ_LIBDIR = $$PWD/../../build/tarzan/e7
TZ_LIB    = $$TZ_LIBDIR/libtarzan.a
!exists($$TZ_LIB):warning("$$TZ_LIB missing: run `make tarzan-lib` first")
LIBS += -L$$TZ_LIBDIR libtarzan.a libgcc.a
PRE_TARGETDEPS += $$TZ_LIB

include(../../common/e7pad/e7pad.pri)
include(../../common/e7brightness/e7brightness.pri)
include(../../common/e7vibra/e7vibra.pri)

symbian {
    TARGET.UID3          = 0xE1A57035
    DEPLOYMENT.display_name = "Tarzan"
    ICON                 = qt/tarzan.svg
    TARGET.CAPABILITY   += LocalServices NetworkServices
    # the ROM (16 MB), the N64's memory (4 MB) and textures
    TARGET.EPOCHEAPSIZE  = 0x400000 0x6000000
    TARGET.EPOCSTACKSIZE = 0x14000
    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor -llibm -llibc
    LIBS += -lavkon                                 # several keys at once (common/e7input)
    LIBS += -lremconcoreapi -lremconinterfacebase   # volume keys (common/gamevolume)
    QMAKE_tarzan_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000

    QMAKE_CXXFLAGS += -O2 -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
