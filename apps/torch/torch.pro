TEMPLATE = app
TARGET   = torch
QT      += declarative
!symbian: QMAKE_LIBS_OPENGL =

include(../../common/homewidget/homewidget.pri)
include(../../common/homewidget/tilesnapshot.pri)
include(../../common/smoothview/smoothview.pri)
INCLUDEPATH += src
HEADERS   += src/torch.h
SOURCES   += main.cpp src/torch.cpp
RESOURCES += torch.qrc
OTHER_FILES += qml/*.qml icons/*.svg

symbian {
    TARGET.UID3          = 0xE1A5700A
    VERSION = 1.0.6
    DEPLOYMENT.display_name = Torch
    TARGET.CAPABILITY += UserEnvironment
    TARGET.EPOCHEAPSIZE  = 0x20000 0x1000000
    ICON = appicon.svg
    SOURCES += src/torch_symbian.cpp
    LIBS += -lecam -lecamadvsettings
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
} else {
    SOURCES += src/torch_stub.cpp
}
