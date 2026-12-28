# Quake III Arena for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# The engine (GLES2 shim renderer, game logic, sound mixer) is cross-compiled by
# Makefile.symbian (`make q3-lib` in the nokia-e7 workspace) into
# build-symbian/libquake3.a. This project is the Qt frontend: fullscreen GLES2,
# c2c-style touch overlay + menu, QAudioOutput. Single player against bots and
# Wi-Fi multiplayer (UDP through Qt sockets; single player uses loopback).
#
# Game data is not included: put baseq3/pak0.pk3 on the phone (see README.E7.md).

TEMPLATE = app
TARGET   = Quake-III-Arena
VERSION  = 4.7.12
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia network
CONFIG  -= qt_quick

SOURCES += qt/main.cpp
HEADERS += code/e7/e7_host.h
INCLUDEPATH += code/e7

Q3_LIBDIR = $$PWD/build-symbian
Q3_LIB = $$Q3_LIBDIR/libquake3.a
!exists($$Q3_LIB):warning("$$Q3_LIB missing: run `make q3-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>, so give a search
# path + bare file name; -lgcc again after it for its __aeabi_* helpers
LIBS += -L$$Q3_LIBDIR libquake3.a libgcc.a
PRE_TARGETDEPS += $$Q3_LIB

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

INCLUDEPATH += $$PWD/../../common/gamevolume
HEADERS += $$PWD/../../common/gamevolume/gamevolume.h

symbian {
    TARGET.UID3         = 0xE1A57016
    # launcher caption; the binary, UID and data folder keep the old name
    DEPLOYMENT.display_name = "Quake III Arena"
    # NetworkServices: UDP multiplayer (two phones over Wi-Fi)
    TARGET.CAPABILITY   += NetworkServices LocalServices
    # engine hunk + zone + sound come out of malloc (com_hunkMegs 40 etc.)
    TARGET.EPOCHEAPSIZE = 0x400000 0x8000000
    TARGET.EPOCSTACKSIZE = 0x40000

    # accmonitor: HDMI cable detection (TV out), no capabilities needed
    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor
    LIBS += -lremconcoreapi -lremconinterfacebase   # volume keys (gamevolume.h)
    # avkon: SetKeyblockMode (several keys at once, common/e7input)
    LIBS += -lavkon

    # engine is compiled for VFPv2 (softfp ABI)
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    ICON = qt/quake3.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
