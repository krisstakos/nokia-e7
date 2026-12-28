TEMPLATE = app
TARGET   = radio
QT      += declarative network
CONFIG  += mobility
include(../../common/smoothview/smoothview.pri)
include(../../common/homewidget/homewidget.pri)
include(../../common/homewidget/tilesnapshot.pri)
MOBILITY += multimedia
!symbian: QMAKE_LIBS_OPENGL =

INCLUDEPATH += src
HEADERS += src/audiosink.h src/streamplayer.h src/fmtuner.h src/fmtx.h src/library.h src/musicplayer.h src/volumekeys.h src/radiolog.h
SOURCES += main.cpp src/streamplayer.cpp src/fmtuner.cpp src/fmtx.cpp src/library.cpp src/musicplayer.cpp src/volumekeys.cpp
RESOURCES += radio.qrc
OTHER_FILES += qml/*.qml qml/*.js icons/*.svg

symbian {
    SOURCES += src/symbian/audiosink_symbian.cpp src/symbian/fmtuner_symbian.cpp src/symbian/fmtx_symbian.cpp
    TARGET.UID3          = 0xE1A57007
    DEPLOYMENT.display_name = "Omni Radio"
    # NetworkServices: internet radio. ReadUserData: music files.
    # WriteUserData + MultimediaDD: the FM transmitter (and its RDS text).
    # MultimediaDD can't be self-signed: install on firmware with the
    # install-server patch (Delight) or sign it accordingly.
    TARGET.CAPABILITY   += NetworkServices ReadUserData WriteUserData UserEnvironment MultimediaDD
    TARGET.EPOCHEAPSIZE  = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    # HTTPS streams: mbedTLS (make radio-lib -> build-symbian/libmbedtls.a).
    TLS_LIBDIR = $$PWD/build-symbian
    INCLUDEPATH += ../moonlight/third_party/mbedtls/include tls
    DEFINES += MBEDTLS_USER_CONFIG_FILE=\\\"mbedtls_radio_config.h\\\"
    HEADERS += tls/tlsreply.h
    SOURCES += tls/tlsreply.cpp tls/tls_platform.cpp
    LIBS += -L$$TLS_LIBDIR libmbedtls.a libgcc.a
    LIBS += -lrandom -llibpthread -llibc
    PRE_TARGETDEPS += $$TLS_LIBDIR/libmbedtls.a
    LIBS += -lmediaclientaudiostream -leuser -laudiooutputrouting -lremconcoreapi -lremconinterfacebase
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
} else {
    SOURCES += src/audiosink_null.cpp
}
