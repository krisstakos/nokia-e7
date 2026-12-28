TEMPLATE = app
TARGET   = hlstest
QT      += declarative network
CONFIG  += mobility
MOBILITY += multimedia
!symbian: QMAKE_LIBS_OPENGL =

# Spike: plays HLS on the E7 by demuxing it in-app and serving it to the
# phone's own (hardware-decoding) media player over RTSP on 127.0.0.1.
INCLUDEPATH += src
HEADERS += src/log.h src/aes128.h src/h264.h src/tsdemux.h src/hlsclient.h src/rtspserver.h src/streamengine.h
SOURCES += main.cpp src/log.cpp src/aes128.cpp src/h264.cpp src/tsdemux.cpp src/hlsclient.cpp src/rtspserver.cpp src/streamengine.cpp
RESOURCES += hlstest.qrc
OTHER_FILES += qml/*.qml

symbian {
    TARGET.UID3          = 0xE1A57050
    TARGET.CAPABILITY   += NetworkServices ReadUserData WriteUserData
    TARGET.EPOCHEAPSIZE  = 0x20000 0x3000000
    TARGET.EPOCSTACKSIZE = 0x14000
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
