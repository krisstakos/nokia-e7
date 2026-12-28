# Fixed screen brightness while the app is in front (e7brightness.h).
# In the .pro: include(../../common/e7brightness/e7brightness.pri)
INCLUDEPATH += $$PWD
DEPENDPATH  += $$PWD
HEADERS += $$PWD/e7brightness.h $$PWD/e7brightness_p.h $$PWD/e7brightness_qml.h
SOURCES += $$PWD/e7brightness.cpp
symbian: LIBS += -lhwrmlightclient
