# E7 Torrent: BitTorrent for the Nokia E7 (and other Symbian^3/Anna/Belle phones).
#
# src/core is the engine (pure Qt Core/Network + mbedTLS); src/ui is the
# QML-facing glue; qml/ is the UI. On Symbian mbedTLS is prebuilt by
# Makefile.symbian (`make torrent-lib`); `make torrent` does both steps.
TEMPLATE = app
TARGET   = torrent
QT      += declarative network
include(../../common/smoothview/smoothview.pri)
include(core.pri)
!symbian: QMAKE_LIBS_OPENGL =

INCLUDEPATH += src/ui
HEADERS += src/ui/torrentapp.h src/ui/files.h
SOURCES += main.cpp src/ui/torrentapp.cpp src/ui/files.cpp
RESOURCES += torrent.qrc
OTHER_FILES += qml/*.qml qml/*.js icons/*.svg README.md

symbian {
    VERSION = 4.7.5
    TARGET.UID3          = 0xE1A57090
    # NetworkServices: peers (TCP in/out), trackers (HTTP/HTTPS/UDP), DHT (UDP).
    # Downloads go to public folders (E:/Torrents by default): nothing else needed.
    TARGET.CAPABILITY   += NetworkServices
    TARGET.EPOCHEAPSIZE  = 0x100000 0x4000000
    TARGET.EPOCSTACKSIZE = 0x14000
    # Offer to open .torrent files handed over by the browser.
    RSS_RULES += "datatype_list = { DATATYPE { priority = EDataTypePriorityHigh; type = \"application/x-bittorrent\"; } };"
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
