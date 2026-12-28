TEMPLATE = app
TARGET   = localsend
QT      += declarative network
include(../../common/smoothview/smoothview.pri)
!symbian: QMAKE_LIBS_OPENGL =

INCLUDEPATH += src
HEADERS += src/json.h src/httpserver.h src/localsend.h src/files.h
SOURCES += main.cpp src/json.cpp src/httpserver.cpp src/localsend.cpp src/files.cpp
RESOURCES += localsend.qrc
!symbian: HEADERS += src/testhook.h
OTHER_FILES += qml/*.qml qml/*.js icons/*.svg

symbian {
    VERSION = 4.7.7
    TARGET.UID3          = 0xE1A57009
    # NetworkServices: the HTTP server, multicast announcements and uploads.
    # Files are read from and saved to public folders (E:, F:, C:/Data): no
    # other capabilities needed.
    TARGET.CAPABILITY   += NetworkServices
    TARGET.EPOCHEAPSIZE  = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
