TEMPLATE = app
TARGET   = stocks
QT      += declarative network script
!symbian: QMAKE_LIBS_OPENGL =

include(../../common/homewidget/homewidget.pri)
include(../../common/homewidget/tilesnapshot.pri)
include(../../common/smoothview/smoothview.pri)
include(../torrent/httpclient.pri)
HEADERS   += src/history.h src/linechart.h src/marketdata.h
SOURCES   += main.cpp src/history.cpp src/linechart.cpp src/marketdata.cpp
RESOURCES += stocks.qrc
OTHER_FILES += qml/*.qml qml/*.js icons/*.svg

symbian {
    TARGET.UID3          = 0xE1A57005
    VERSION = 4.7.9
    DEPLOYMENT.display_name = Stocks
    # NetworkServices: quotes (Tencent) and charts (Sina).
    TARGET.CAPABILITY   += NetworkServices
    TARGET.EPOCHEAPSIZE  = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
