# Bluetooth gamepad tester for the Nokia E7: connects a pad through the
# e7pad module (common/e7pad) and shows every input live, plus the raw
# HID report, so unknown controllers can be mapped.
# Plan: games/sm64/BLUETOOTH_GAMEPAD_PLAN.md (Phase 1 spike + Phase 2 debug view).

TEMPLATE = app
TARGET   = padtest
VERSION  = 4.7.27
CONFIG  -= qt_quick
DEFINES += PADTEST_GYRO_PROBE

HEADERS += padview.h padmotion.h
SOURCES += main.cpp padview.cpp

include(../../common/e7pad/e7pad.pri)

symbian {
    TARGET.UID3          = 0xE1A57040
    DEPLOYMENT.display_name = "Pad Test"
    # Bluetooth sockets + SDP; both user-grantable (self-signed is fine)
    TARGET.CAPABILITY   += LocalServices NetworkServices
    LIBS += -lecom
    bttrial {
        CONFIG += btwatch
        TARGET.CAPABILITY += WriteDeviceData
        DEFINES += PADTEST_BTTRIAL
        HEADERS += bttrial.h
    }
    btwatch {
        TARGET.CAPABILITY += ReadDeviceData
        DEFINES += PADTEST_BTWATCH
        LIBS += -lcentralrepository
    }
    TARGET.EPOCHEAPSIZE  = 0x20000 0x1000000
    ICON = appicon.svg
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
