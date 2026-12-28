# Crash Bandicoot 2 (c2c static recompilation) for the Nokia E7 (Symbian^3 / Anna / Belle).
#
#   make c2c        # in the nokia-e7 workspace -> out/c2c.sis
#
# The recompiled game, the PCSX core and the ReARMed gpulib/gpu_unai/dfsound
# plugins are cross-compiled by e7/Makefile.symbian (`make c2c-lib`, nokia-cxx)
# into build/c2c-e7/libc2c.a. This project is the Qt frontend (e7/qt/main.cpp):
# game thread, GLES2 renderer (e7/qt/c2c_hwgl.cpp) or gpu_unai + GLES2 blit (4:3 / widescreen hack / stretch, FXAA), touch +
# QWERTY input, QAudioOutput.
#
# No game data is included: copy your own PAL disc image (SCES-00967) to
# E:\c2c\ (see e7/README.md).

TEMPLATE = app
TARGET   = c2c
VERSION  = 4.7.12
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia
CONFIG  -= qt_quick

SOURCES += e7/qt/main.cpp e7/qt/c2c_hwgl.cpp
include(../../common/e7brightness/e7brightness.pri)
HEADERS += e7/port/c2c_port.h e7/port/c2c_hwgpu.h e7/qt/c2c_hwgl.h
INCLUDEPATH += e7/port e7/qt

C2C_LIBDIR = $$PWD/../../build/c2c-e7
C2C_LIB    = $$C2C_LIBDIR/libc2c.a
CXXR       = /opt/symbian/cxx
!exists($$C2C_LIB):warning("$$C2C_LIB missing: run `make c2c-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>: search path + file name
LIBS += -L$$C2C_LIBDIR libc2c.a -L$$CXXR/lib libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$C2C_LIB

INCLUDEPATH += $$PWD/../../common/gamevolume
HEADERS += $$PWD/../../common/gamevolume/gamevolume.h

symbian {
    LIBS += -lremconcoreapi -lremconinterfacebase
    TARGET.UID3          = 0xE1A57034
    DEPLOYMENT.display_name = "Crash Bandicoot 2"
    ICON                 = e7/qt/c2c.svg
    TARGET.CAPABILITY    = LocalServices NetworkServices
    # PSX RAM/VRAM are static; the heap holds the plugins' buffers and Qt
    TARGET.EPOCHEAPSIZE  = 0x400000 0x4000000
    # the GUI thread only; the game runs on its own 1 MB stack (QThread)
    TARGET.EPOCSTACKSIZE = 0x14000

    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor -llibpthread -llibm -llibc
    # avkon: SetKeyblockMode (several keys at once, common/e7input)
    LIBS += -lavkon

    # several MB of code: Qt's default -Tdata 0x400000 would overlap .text
    QMAKE_c2c_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000

    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
