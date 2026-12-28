# sm64ex for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# The game itself is games/sm64/sm64ex (n64decomp + sm64ex PC port), compiled
# into build/us_symbian/libsm64.a by `make sm64-lib`. This project is the Qt
# frontend: fullscreen GLES2 surface, multitouch + QWERTY input, QAudioOutput.
#
# You need your own ROM for the assets (see games/sm64/README.md).

TEMPLATE = app
TARGET   = sm64
VERSION = 4.7.13
DEFINES += SM64_APP_VERSION=\\\"$$VERSION\\\"
QT      += opengl multimedia
CONFIG  -= qt_quick

SOURCES += qt/main.cpp
HEADERS += sm64ex/src/pc/e7/e7_host.h
INCLUDEPATH += sm64ex/src/pc/e7

SM64_VERSION = us
SM64_LIBDIR = $$PWD/sm64ex/build/$${SM64_VERSION}_symbian
SM64_LIB = $$SM64_LIBDIR/libsm64.a
!exists($$SM64_LIB):warning("$$SM64_LIB missing: run `make sm64-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>, so give a search
# path + bare file name; -lgcc again after it for its __aeabi_* helpers
LIBS += -L$$SM64_LIBDIR libsm64.a libgcc.a
PRE_TARGETDEPS += $$SM64_LIB

DEFINES += E7PAD_GAME_BUILD
include(../../common/e7pad/e7pad.pri)

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

INCLUDEPATH += $$PWD/../../common/gamevolume
HEADERS += $$PWD/../../common/gamevolume/gamevolume.h

symbian {
    LIBS += -lremconcoreapi -lremconinterfacebase
    TARGET.UID3         = 0xE1A57010
    # launcher caption; the binary, UID and data folder keep the old name
    DEPLOYMENT.display_name = "Super Mario 64"
    TARGET.CAPABILITY += LocalServices NetworkServices
    # Main pool is 11 MB, GL/texture cache and Qt need more; the E7 has 256 MB.
    TARGET.EPOCHEAPSIZE = 0x400000 0x6000000
    TARGET.EPOCSTACKSIZE = 0x14000

    # accmonitor: HDMI cable detection (TV out), no capabilities needed
    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor
    # avkon: SetKeyblockMode (several keys at once, common/e7input)
    LIBS += -lavkon

    # The exe embeds all assets (~20 MB of read-only data in .text). Qt's
    # default -Tdata 0x400000 would overlap it, so move .data far up.
    QMAKE_sm64_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000 \
        --wrap=sinf --wrap=cosf --wrap=sqrtf --wrap=sqrt
    # (sm64ex/src/pc/e7/e7_math.c: the phone's libm computes in software doubles)

    # Game code uses VFPv2 (softfp ABI); tell the loader so it runs in RunFast.
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    # Launcher icon: the HUD Mario head from your ROM, made by qt/mkicon.py
    # during `make sm64-lib`; the generic gamepad until that has run.
    exists($$SM64_LIBDIR/sm64_icon.svg): ICON = $$SM64_LIBDIR/sm64_icon.svg
    else: ICON = qt/sm64.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
