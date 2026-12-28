TEMPLATE = app
TARGET   = docs
QT      += declarative xml
include(../../common/smoothview/smoothview.pri)
!symbian: QMAKE_LIBS_OPENGL =

INCLUDEPATH += src
HEADERS += src/zip.h src/docio.h src/pdf.h src/documents.h src/xlsx.h
SOURCES += main.cpp src/zip.cpp src/docio.cpp src/pdf.cpp src/documents.cpp src/xlsx.cpp
RESOURCES += docs.qrc
OTHER_FILES += qml/*.qml qml/*.js icons/*.svg

symbian {
    CONFIG += mobility
    MOBILITY += systeminfo
    VERSION = 4.7.7
    TARGET.UID3          = 0xE1A57008
    # Documents live in public folders (E:, F:, C:/Data): no capabilities needed.
    TARGET.CAPABILITY    =
    TARGET.EPOCHEAPSIZE  = 0x20000 0x3000000
    TARGET.EPOCSTACKSIZE = 0x14000
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
