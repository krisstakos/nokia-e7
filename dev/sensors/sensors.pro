TEMPLATE = app
TARGET   = sensors
QT      += declarative

# Qt Mobility (in ROM on Anna/Belle): add the modules you use.
CONFIG   += mobility
MOBILITY += sensors location

HEADERS   += sensorbridge.h
SOURCES   += main.cpp sensorbridge.cpp
RESOURCES += sensors.qrc

symbian {
    TARGET.UID3          = 0xE1A57002
    ICON = appicon.svg
    # Location is user-grantable, so a self-signed package may request it.
    TARGET.CAPABILITY   += Location
    TARGET.EPOCHEAPSIZE  = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
