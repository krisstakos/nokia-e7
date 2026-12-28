# Bluetooth gamepads for the game ports (e7pad.h): HID host over L2CAP.
# In the .pro: include(../../common/e7pad/e7pad.pri)
# The app needs TARGET.CAPABILITY += LocalServices (Bluetooth sockets, SDP);
# both are user-grantable, so a self-signed .sis is fine.
INCLUDEPATH += $$PWD
DEPENDPATH  += $$PWD
HEADERS += $$PWD/e7pad.h $$PWD/e7pad_hid.h $$PWD/e7pad_internal.h $$PWD/e7pad_game.h
HEADERS += $$PWD/e7pad_timer.h $$PWD/e7pad_motion.h
HEADERS += $$PWD/e7pad_sixaxis.h
SOURCES += $$PWD/e7pad.cpp $$PWD/e7pad_hid.cpp
SOURCES += $$PWD/e7pad_game_settings.cpp
symbian {
    SOURCES += $$PWD/e7pad_bt_symbian.cpp
    LIBS += -lesock -lbluetooth -lbtextnotifiers -lsdpagent -lsdpdatabase -lbtdevice
} else {
    SOURCES += $$PWD/e7pad_bt_stub.cpp
}
