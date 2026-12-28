# Crash/hang diagnostics for the game ports (e7diag.h).
# In the .pro: include(../../common/e7diag/e7diag.pri)
INCLUDEPATH += $$PWD
HEADERS += $$PWD/e7diag.h
symbian: LIBS += -lhal
