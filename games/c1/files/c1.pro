# Crash Bandicoot (c1 decompilation) for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# The game is src/ cross-compiled by Makefile.symbian (`make c1-lib` in the
# nokia-e7 workspace) into build-symbian/libc1.a. This project is the Qt
# frontend: fullscreen GLES2 surface, touch + QWERTY input, QAudioOutput.
#
# You need the game's own data (streams/*.nsd|nsf, see streams/README.md).

TEMPLATE = app
TARGET   = c1
VERSION  = 4.7.12
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia
CONFIG  -= qt_quick

SOURCES += qt/main.cpp
HEADERS += src/e7/e7_host.h
INCLUDEPATH += src/e7

C1_LIBDIR = $$PWD/build-symbian
C1_LIB = $$C1_LIBDIR/libc1.a
!exists($$C1_LIB):warning("$$C1_LIB missing: run `make c1-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>, so give a search
# path + bare file name; -lgcc again after it for its __aeabi_* helpers
LIBS += -L$$C1_LIBDIR libc1.a libgcc.a
PRE_TARGETDEPS += $$C1_LIB

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

INCLUDEPATH += $$PWD/../../common/gamevolume
HEADERS += $$PWD/../../common/gamevolume/gamevolume.h

symbian {
    LIBS += -lremconcoreapi -lremconinterfacebase
    TARGET.UID3         = 0xE1A57013
    # launcher caption; the binary, UID and data folder keep the old name
    DEPLOYMENT.display_name = "Crash Bandicoot"
    TARGET.CAPABILITY   = LocalServices NetworkServices
    TARGET.EPOCHEAPSIZE = 0x400000 0x6000000
    TARGET.EPOCSTACKSIZE = 0x14000

    # accmonitor: HDMI cable detection (TV out), no capabilities needed
    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor
    # avkon: SetKeyblockMode (several keys at once, common/e7input)
    LIBS += -lavkon

    # Game code uses VFPv2 (softfp ABI); tell the loader so it runs in RunFast.
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    ICON = qt/c1.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
