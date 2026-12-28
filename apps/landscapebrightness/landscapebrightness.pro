TEMPLATE = app
TARGET = landscapebrightness
VERSION = 1.0.0
QT += gui
DEPLOYMENT.display_name = "Landscape Brightness"

TARGET.UID3 = 0xE1A57019
TARGET.CAPABILITY += WriteDeviceData
TARGET.CAPABILITY -= NetworkServices
LIBS += -lcentralrepository -lws32 -lapgrfx -leikcore -lcone

SOURCES += main.cpp

vendorinfo = "%{\"Me\"}" ":\"Me\""
my_deployment.pkg_prerules = vendorinfo
DEPLOYMENT += my_deployment
