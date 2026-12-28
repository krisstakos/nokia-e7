# Symbian^3 home-screen widget (wide image) for a Qt Quick app.
# In the .pro: include(../../common/homewidget/homewidget.pri)
INCLUDEPATH += $$PWD
HEADERS += $$PWD/homewidget.h $$PWD/hspublisher.h
SOURCES += $$PWD/homewidget.cpp
symbian {
    # hswidgetpublisher.dll is loaded at run time (hs/README.md).
    SOURCES += $$PWD/hspublisher_symbian.cpp
    # TApaTask: hide / bring back the app.
    LIBS += -lapgrfx -lws32 -lcone -leikcore
}
