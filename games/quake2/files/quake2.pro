# Quake II for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# The engine (software renderer, game logic, sound mixer) is cross-compiled by
# Makefile.symbian (`make q2-lib` in the nokia-e7 workspace) into
# build-symbian/libquake2.a. This project is the Qt frontend: fullscreen GLES2
# blit of the software frame, multitouch + QWERTY input, QAudioOutput.
#
# Game data is not included: put baseq2/pak0.pak on the phone (see README.md).

TEMPLATE = app
TARGET   = quake2
VERSION  = 4.7.12
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia network
CONFIG  -= qt_quick
CONFIG  += mobility
MOBILITY += sensors

SOURCES += qt/main.cpp
HEADERS += e7/e7_host.h
INCLUDEPATH += e7

Q2_LIBDIR = $$PWD/build-symbian
Q2_LIB = $$Q2_LIBDIR/libquake2.a
!exists($$Q2_LIB):warning("$$Q2_LIB missing: run `make q2-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>, so give a search
# path + bare file name; -lgcc again after it for its __aeabi_* helpers
LIBS += -L$$Q2_LIBDIR libquake2.a libgcc.a
PRE_TARGETDEPS += $$Q2_LIB

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

INCLUDEPATH += $$PWD/../../common/gamevolume
HEADERS += $$PWD/../../common/gamevolume/gamevolume.h

symbian {
    TARGET.UID3         = 0xE1A57014
    # launcher caption; the binary, UID and data folder keep the old name
    DEPLOYMENT.display_name = "Quake II"
    # multiplayer (UDP); user-grantable, so a self-signed package may ask for it
    TARGET.CAPABILITY   = NetworkServices LocalServices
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

    ICON = qt/quake2.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
