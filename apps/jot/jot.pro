TEMPLATE = app
TARGET   = jot
QT      += declarative
!symbian: QMAKE_LIBS_OPENGL =

include(../../common/homewidget/homewidget.pri)
include(../../common/homewidget/tilesnapshot.pri)
include(../../common/smoothview/smoothview.pri)
include(../../common/e7brightness/e7brightness.pri)
SOURCES   += main.cpp
RESOURCES += jot.qrc
OTHER_FILES += qml/*.qml qml/*.js icons/*.svg

symbian {
    CONFIG += mobility
    MOBILITY += systeminfo
    TARGET.UID3          = 0xE1A57006
    VERSION = 4.7.15
    # No capabilities: notes never leave the phone.
    TARGET.EPOCHEAPSIZE  = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    ICON = appicon.svg
    # Shown as "Notes"; the binary, UID and data keep the old name "jot".
    DEPLOYMENT.display_name = Notes
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
