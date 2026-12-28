TEMPLATE = app
TARGET   = weather
QT      += declarative network
# QML: QtMobility.location for "My Location" (the C++ side doesn't use Mobility).
# Simulator: Mobility pulls in QtOpenGL, whose -lGL/-lGLU dev links the build image lacks.
!symbian: QMAKE_LIBS_OPENGL =

include(../../common/homewidget/homewidget.pri)
include(../../common/homewidget/tilesnapshot.pri)
include(../../common/smoothview/smoothview.pri)
SOURCES   += main.cpp
RESOURCES += weather.qrc
OTHER_FILES += qml/*.qml qml/*.js icons/*.svg

symbian {
    TARGET.UID3          = 0xE1A57004
    VERSION = 4.7.11
    DEPLOYMENT.display_name = Weather
    # NetworkServices: Open-Meteo. Location: "My Location".
    TARGET.CAPABILITY   += NetworkServices Location
    TARGET.EPOCHEAPSIZE  = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
