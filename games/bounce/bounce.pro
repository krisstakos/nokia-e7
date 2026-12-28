# Bounce Boing Touch Voyage for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# The game is the original N-Gage ARM program, turned into an assembler file by
# tools/convert.py; src/ replaces the N-Gage platform and draws on the GPU at
# 640x360. `make bounce` builds build/bounce-e7/libbounce.a first
# (Makefile.symbian), then this Qt frontend and the .sis.

TEMPLATE = app
TARGET   = bounce
VERSION  = 1.0.2
DEFINES += BB_VERSION=\\\"$$VERSION\\\" E7PAD_GAME_BUILD
QT      += opengl multimedia
CONFIG  -= qt_quick

SOURCES += qt/main.cpp
HEADERS += src/bb.h $$PWD/../../common/gamevolume/gamevolume.h

BB_LIBDIR = $$PWD/../../build/bounce-e7
BB_LIB    = $$BB_LIBDIR/libbounce.a
!exists($$BB_LIB):warning("$$BB_LIB missing: run `make bounce-lib` first")
LIBS += -L$$BB_LIBDIR libbounce.a libgcc.a
PRE_TARGETDEPS += $$BB_LIB

include(../../common/e7pad/e7pad.pri)
include(../../common/e7brightness/e7brightness.pri)

symbian {
    TARGET.UID3          = 0xE1A57017
    DEPLOYMENT.display_name = "Bounce Boing Voyage"
    ICON                 = qt/bounce.svg
    TARGET.CAPABILITY   += LocalServices NetworkServices
    TARGET.EPOCHEAPSIZE  = 0x400000 0x6000000
    TARGET.EPOCSTACKSIZE = 0x14000
    LIBS += -llibGLESv2 -llibEGL -lhal
    LIBS += -lavkon                                 # several keys at once (common/e7input)
    LIBS += -lremconcoreapi -lremconinterfacebase   # volume keys (common/gamevolume)
    QMAKE_bounce_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000

    # VFPv2 code, softfp calls
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    pak.sources = $$BB_LIBDIR/bounce.pak
    pak.path    = .
    DEPLOYMENT += pak

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
