# GPU-friendly, antialiased QDeclarativeView setup (setupSmoothView).
# In the .pro: include(../../common/smoothview/smoothview.pri)
INCLUDEPATH += $$PWD
DEPENDPATH  += $$PWD   # rebuild users when the header changes
HEADERS += $$PWD/smoothview.h
!symbian: HEADERS += $$PWD/simhook.h   # Simulator-only test driver (moc)
