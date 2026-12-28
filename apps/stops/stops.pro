# Stops: public transport stops around you with live departures, for the
# Nokia E7. Qt + OpenGL ES 2, no QML. See README.md.
TEMPLATE = app
TARGET   = stops
QT      += opengl network
CONFIG  -= qt_quick

include(../torrent/httpclient.pri)
INCLUDEPATH += src ../../common/e7input
HEADERS += src/transit.h src/live.h src/jobs.h src/https.h src/netlink.h src/netscan.h src/gps.h src/locator.h \
           src/gfx.h src/map.h src/ui.h
SOURCES += main.cpp src/transit.cpp src/live.cpp src/jobs.cpp src/https.cpp src/netlink.cpp src/netscan.cpp src/gps.cpp \
           src/locator.cpp src/gfx.cpp src/map.cpp src/ui.cpp
RESOURCES += stops.qrc

symbian {
    VERSION = 1.0.0
    TARGET.UID3 = 0xE1A570B0
    DEPLOYMENT.display_name = Stops
    ICON = appicon.svg
    # NetworkServices: live times, map, beaconDB. Location: GPS.
    # ReadDeviceData, LocalServices: the cell and the Wi-Fi networks around.
    TARGET.CAPABILITY   += NetworkServices Location LocalServices ReadUserData WriteUserData ReadDeviceData
    TARGET.EPOCHEAPSIZE  = 0x100000 0x4000000
    TARGET.EPOCSTACKSIZE = 0x14000
    INCLUDEPATH += /opt/symbian/sdk/epoc32/include/mw
    LIBS += -llibGLESv2 -llibEGL -letel3rdparty -lconnmon -lesock -lextendedconnpref -lnetmeta -llbs -lavkon

    # qmake's defaults are -Os and soft float: the GUI thread does real maths
    QMAKE_CFLAGS   += -O2 -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp
    QMAKE_CXXFLAGS += -O2 -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    timetable.sources = data/bulgaria.trn
    timetable.path = /data/Stops
    DEPLOYMENT += timetable

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
