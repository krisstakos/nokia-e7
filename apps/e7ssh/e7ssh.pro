TEMPLATE = app
TARGET   = e7ssh
QT      += declarative network
include(../../common/smoothview/smoothview.pri)
include(../../common/e7brightness/e7brightness.pri)
!symbian: QMAKE_LIBS_OPENGL =

INCLUDEPATH += src
HEADERS += src/sshclient.h src/sshwire.h src/vt.h src/session.h src/manager.h src/terminalitem.h \
           src/crypto/sshcrypto.h src/crypto/tweetnacl.h src/fonts/spleen.h
SOURCES += main.cpp src/sshclient.cpp src/vt.cpp src/session.cpp src/manager.cpp src/terminalitem.cpp \
           src/crypto/sshcrypto.c src/crypto/tweetnacl.c src/crypto/randombytes.cpp
RESOURCES += e7ssh.qrc
!symbian: HEADERS += src/testhook.h
OTHER_FILES += qml/*.qml qml/*.js icons/*.svg tools/*.py

symbian {
    # The GCCE mkspec passes no -O for C files (so the crypto was built at
    # -O0, several times slower) and -Os for C++. The X25519/Ed25519 math,
    # ChaCha20-Poly1305 and the cell renderer all run on the UI thread.
    QMAKE_CFLAGS   += -O2 -mtune=arm1136j-s
    QMAKE_CXXFLAGS += -O2 -mtune=arm1136j-s
    VERSION = 4.7.8
    TARGET.UID3          = 0xE1A57011
    # NetworkServices: the SSH connections. Nothing else.
    TARGET.CAPABILITY   += NetworkServices
    TARGET.EPOCHEAPSIZE  = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    LIBS += -lrandom
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
