# Phone vibration for the game ports (e7vibra.h).
# In the .pro: include(../../common/e7vibra/e7vibra.pri)
INCLUDEPATH += $$PWD
DEPENDPATH  += $$PWD
HEADERS += $$PWD/e7vibra.h
SOURCES += $$PWD/e7vibra.cpp
symbian: LIBS += -lhwrmvibraclient
