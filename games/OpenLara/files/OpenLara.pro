# OpenLara (classic fixed-point engine) for the Nokia E7 (Symbian^3 / Anna / Belle).
#
#   make openlara        # in the nokia-e7 workspace -> out/OpenLara.sis
#
# The engine is built straight into the app through its __GBA_WIN__ code path
# (GBA level data, mono 8-bit mixer) with a GLES2 renderer (render_gl.cpp) in
# place of the software rasterizer; src/platform/e7 also holds the Qt frontend
# (QAudioOutput, keyboard + touch overlay).
# Game data is not included: see src/platform/e7/README.md.

TEMPLATE = app
TARGET   = OpenLara
VERSION  = 4.7.12
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia
CONFIG  -= qt_quick

E7DIR = $$PWD/src/platform/e7
INCLUDEPATH += $$PWD/src/fixed $$PWD/src/platform/gba $$E7DIR

SOURCES += $$E7DIR/e7_qt.cpp \
           $$E7DIR/e7_engine.cpp \
           $$PWD/src/fixed/common.cpp \
           $$E7DIR/render_gl.cpp \
           $$PWD/src/platform/gba/sound.cpp
HEADERS += $$E7DIR/e7_host.h

DEFINES += __GBA_WIN__ __E7__
# workload profiling build (writes C:/data/openlara/prof.log): touch sources/OpenLara/E7_PROFILE
exists($$PWD/E7_PROFILE): DEFINES += E7_PROFILE
# VFP hardware float (softfp ABI, like the Quake 2 port): the renderer projects in float
QMAKE_CXXFLAGS += -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp -O3 -ffast-math -fomit-frame-pointer -fno-strict-aliasing -fpermissive -w
QMAKE_CXXFLAGS_RELEASE -= -O2

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

INCLUDEPATH += $$PWD/../../common/gamevolume
HEADERS += $$PWD/../../common/gamevolume/gamevolume.h

symbian {
    LIBS += -lremconcoreapi -lremconinterfacebase
    TARGET.UID3         = 0xE1A57015
    # launcher caption; the binary, UID and data folder keep the old name
    DEPLOYMENT.display_name = "Tomb Raider"
    TARGET.CAPABILITY   = LocalServices NetworkServices
    TARGET.EPOCHEAPSIZE = 0x600000 0x6000000
    TARGET.EPOCSTACKSIZE = 0x40000

    LIBS += -llibGLESv2 -llibEGL -lhal
    # avkon: SetKeyblockMode (several keys at once, common/e7input)
    LIBS += -lavkon

    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    ICON = src/platform/e7/openlara.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
