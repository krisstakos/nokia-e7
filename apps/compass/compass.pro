TEMPLATE = app
TARGET   = compass
VERSION  = 4.7.5
QT      += declarative
!symbian: QMAKE_LIBS_OPENGL =

# Qt Mobility (in ROM on Anna/Belle).
CONFIG   += mobility
MOBILITY += sensors

include(../../common/smoothview/smoothview.pri)
include(../../common/e7brightness/e7brightness.pri)
INCLUDEPATH += src
HEADERS   += src/sensorhub.h src/dialprovider.h
SOURCES   += main.cpp src/sensorhub.cpp src/dialprovider.cpp
RESOURCES += compass.qrc
OTHER_FILES += qml/*.qml

symbian {
    TARGET.UID3          = 0xE1A57012
    TARGET.EPOCHEAPSIZE  = 0x20000 0x1000000
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
} else {
    HEADERS += src/testhook.h
}
