# Half-Life for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# games/halflife is Valve's HL1 SDK; the engine is Xash3D FWGS (sources/xash3d-fwgs)
# and the game/client code is hlsdk-portable (sources/hlsdk-portable). All of it is
# statically linked into build/halflife-e7/libhalflife.a by e7/Makefile.symbian
# (`make halflife-lib`). This project is the Qt frontend: fullscreen GLES2 blit
# of the software frame, multitouch + QWERTY input, QAudioOutput, HDMI, vibra.
#
# Game data is not included: copy the valve folder of your own Half-Life
# install to E:\halflife\valve (see e7/README.md). extras.pk3 (Xash's touch
# buttons and fonts) is installed with the app.

TEMPLATE = app
TARGET   = halflife
VERSION  = 4.7.13
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia network
CONFIG  -= qt_quick

SOURCES += e7/qt/main.cpp
HEADERS += e7/platform/e7_host.h $$PWD/../../common/gamevolume/gamevolume.h
INCLUDEPATH += $$PWD/../../common/gamevolume
INCLUDEPATH += e7/platform

HL_LIBDIR = $$PWD/../../build/halflife-e7
HL_LIB    = $$HL_LIBDIR/libhalflife.a
CXXR      = /opt/symbian/cxx
!exists($$HL_LIB):warning("$$HL_LIB missing: run `make halflife-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>: search path + file name
LIBS += -L$$HL_LIBDIR libhalflife.a \
        -L$$CXXR/lib libvorbisfile.a libvorbis.a libogg.a libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$HL_LIB

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

symbian {
    TARGET.UID3          = 0xE1A57033
    DEPLOYMENT.display_name = "Half-Life"
    ICON                 = e7/halflife.svg
    TARGET.CAPABILITY    = NetworkServices LocalServices
    TARGET.EPOCHEAPSIZE  = 0x400000 0x8000000
    # the engine runs on the GUI thread and some engine paths keep big locals
    TARGET.EPOCSTACKSIZE = 0x14000

    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor -llibz -llibpthread -llibm -llibc -llibdl
    # avkon: SetKeyblockMode (several keys at once, common/e7input)
    LIBS += -lavkon
    LIBS += -lremconcoreapi -lremconinterfacebase   # volume keys (common/gamevolume)

    # several MB of code: Qt's default -Tdata 0x400000 would overlap .text
    QMAKE_halflife_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000

    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    extras.sources = $$HL_LIBDIR/extras.pk3
    extras.path    = .
    DEPLOYMENT += extras

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
