MBED = $$PWD/third_party/mbedtls
INCLUDEPATH += $$PWD/src/core $$PWD/e7 $$MBED/include
DEFINES += MBEDTLS_USER_CONFIG_FILE=\\\"mbedtls_e7_config.h\\\"
HEADERS += $$PWD/src/core/httpclient.h
SOURCES += $$PWD/src/core/httpclient.cpp $$PWD/e7/e7_platform.cpp

symbian {
    MBED_LIB = $$PWD/build-symbian/libmbedtls-e7.a
    !exists($$MBED_LIB):warning("$$MBED_LIB missing: run make torrent-lib first")
    LIBS += -L$$PWD/build-symbian libmbedtls-e7.a libgcc.a
    LIBS += -lrandom -leuser -llibc -llibm
    PRE_TARGETDEPS += $$MBED_LIB
} else {
    SOURCES += $$files($$MBED/library/*.c)
}
