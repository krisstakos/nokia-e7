# Moonlight (GameStream / Sunshine client) for the Nokia E7.
#
# The protocol core (moonlight-common-c, ENet, Reed-Solomon FEC, mbedTLS 3.6
# with TLS 1.2/1.3) is cross-compiled by Makefile.symbian (`make moonlight-lib`)
# into build-symbian/libmoonlight.a. This project is the Qt app: pairing and
# the HTTPS control API, the stream session, input, and hardware H.264
# decoding through DevVideo (Broadcom BCM2727) onto an NGA surface.
TEMPLATE = app
TARGET   = moonlight
QT      += declarative
include(../../common/smoothview/smoothview.pri)

ML_LIBDIR = $$PWD/build-symbian
ML_LIB = $$ML_LIBDIR/libmoonlight.a
!exists($$ML_LIB):warning("$$ML_LIB missing: run `make moonlight-lib` first")

INCLUDEPATH += src e7 \
    third_party/moonlight-common-c/src \
    third_party/mbedtls/include \
    third_party/opus/include
DEFINES += MBEDTLS_USER_CONFIG_FILE=\\\"mbedtls_e7_config.h\\\"

HEADERS += src/controller.h src/gamestream.h src/httpclient.h src/identity.h \
           src/session.h src/streamview.h src/videodecoder.h src/discovery.h src/gamepadoverlay.h \
           src/audiooutput.h src/rumble.h
SOURCES += main.cpp src/controller.cpp src/gamestream.cpp src/httpclient.cpp src/identity.cpp \
           src/session.cpp src/streamview.cpp src/discovery.cpp src/gamepadoverlay.cpp e7/e7_platform.cpp
RESOURCES += moonlight.qrc
OTHER_FILES += qml/*.qml

symbian {
    SOURCES += src/symbian/videodecoder_symbian.cpp src/symbian/audiooutput_symbian.cpp src/symbian/rumble_symbian.cpp
    INCLUDEPATH += $$EPOCROOT/epoc32/include/platform
    TARGET.UID3          = 0xE1A57080
    # NetworkServices: GameStream control (TCP) and the stream (UDP).
    TARGET.CAPABILITY   += NetworkServices
    TARGET.EPOCHEAPSIZE  = 0x100000 0x4000000
    TARGET.EPOCSTACKSIZE = 0x14000
    # the symbian spec turns every LIBS entry into -l:<entry>
    LIBS += -L$$ML_LIBDIR libmoonlight.a libgcc.a
    LIBS += -ldevvideo -lmediaclientaudiostream -lhwrmvibraclient -lremconcoreapi -lremconinterfacebase -lws32 -lcone -lrandom -leuser -llibpthread -llibc -llibm
    PRE_TARGETDEPS += $$ML_LIB
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
