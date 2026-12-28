TEMPLATE = app
TARGET   = qrscan
QT      += declarative
!symbian: QMAKE_LIBS_OPENGL =

include(../../common/smoothview/smoothview.pri)
INCLUDEPATH += src
HEADERS   += src/safety.h src/camerabackend.h src/decoder.h src/scanner.h src/qrtools.h \
             src/quirc/quirc.h src/quirc/quirc_internal.h
SOURCES   += main.cpp src/safety.cpp src/decoder.cpp src/scanner.cpp src/qrtools.cpp \
             src/quirc/quirc.c src/quirc/decode.c src/quirc/identify.c src/quirc/version_db.c
RESOURCES += qrscan.qrc
OTHER_FILES += qml/*.qml
QMAKE_CFLAGS += -std=gnu99
# quirc's perspective fitting in single precision: about twice as fast on the
# E7's VFP, and plenty for a camera image.
DEFINES += QUIRC_FLOAT_TYPE=float

symbian {
    TARGET.UID3          = 0xE1A570A0
    VERSION = 1.2.1
    DEPLOYMENT.display_name = QR Scanner
    ICON = appicon.svg
    # UserEnvironment: the camera.
    TARGET.CAPABILITY   += UserEnvironment
    TARGET.EPOCHEAPSIZE  = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    # The decoder is mostly arithmetic, much of it floating point (quirc's
    # perspective fitting). Qt's defaults for C are no optimisation and
    # software floating point: about 20x slower here. Build for the E7's
    # ARM11 with its VFPv2 unit (softfp ABI: calls stay compatible with Qt).
    QMAKE_CFLAGS   += -O2 -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp
    QMAKE_CXXFLAGS += -O2 -march=armv6 -mtune=arm1136j-s -mfpu=vfp -mfloat-abi=softfp
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2
    SOURCES += src/camera_symbian.cpp
    LIBS += -lecam -lecamadvsettings -lfbscli -lhwrmvibraclient
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
} else {
    SOURCES += src/camera_stub.cpp
    RESOURCES += test.qrc
}
