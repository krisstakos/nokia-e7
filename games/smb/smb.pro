# SMB Vanilla (Super Mario Bros / Lost Levels decompilation) for the Nokia E7.
#
# The game is sources/SMB-Vanilla (smbcore + software rasterizer + Nes_Snd_Emu), built by
# src/platform/e7/Makefile.symbian (`make smb-lib`, nokia-cxx) into build/smb-e7/libsmb.a.
# This project is the Qt frontend: fullscreen GLES2 stretch to the whole screen,
# QWERTY keyboard input (no touch controls), QAudioOutput.
#
# No game data is included: copy your own smb.nes (or smb2j.fds) to E:\smb\.

TEMPLATE = app
TARGET   = smb
VERSION  = 4.7.12
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia
CONFIG  -= qt_quick

E7DIR = $$PWD/../../sources/SMB-Vanilla/src/platform/e7
SOURCES += $$E7DIR/qt/main.cpp
include(../../common/e7brightness/e7brightness.pri)
HEADERS += $$E7DIR/e7_game.h
INCLUDEPATH += $$E7DIR

SMB_LIBDIR = $$PWD/../../build/smb-e7
SMB_LIB    = $$SMB_LIBDIR/libsmb.a
CXXR       = /opt/symbian/cxx
!exists($$SMB_LIB):warning("$$SMB_LIB missing: run `make smb-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>: search path + file name
LIBS += -L$$SMB_LIBDIR libsmb.a -L$$CXXR/lib libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$SMB_LIB

INCLUDEPATH += $$PWD/../../common/gamevolume
HEADERS += $$PWD/../../common/gamevolume/gamevolume.h

symbian {
    LIBS += -lremconcoreapi -lremconinterfacebase
    TARGET.UID3          = 0xE1A57041
    DEPLOYMENT.display_name = "Super Mario Bros"
    ICON                 = appicon.svg
    TARGET.CAPABILITY    = LocalServices NetworkServices
    TARGET.EPOCHEAPSIZE  = 0x100000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000

    LIBS += -llibGLESv2 -llibEGL -lhal -llibm -llibc

    # the game uses VFPv2 (softfp ABI)
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
