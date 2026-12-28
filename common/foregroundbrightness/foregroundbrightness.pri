symbian {
    INCLUDEPATH += $$PWD
    HEADERS += $$PWD/foregroundbrightness.h
    SOURCES += $$PWD/foregroundbrightness.cpp
    TARGET.CAPABILITY += WriteDeviceData
    LIBS += -lcentralrepository -lefsrv -lws32 -leikcore -lcone
}
