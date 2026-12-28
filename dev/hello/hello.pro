TEMPLATE = app
TARGET   = hello
QT      += declarative

SOURCES   += main.cpp
RESOURCES += hello.qrc

symbian {
    # 0xE... = unprotected test range, fine for self-signed packages.
    TARGET.UID3        = 0xE1A57001
    ICON = appicon.svg
    TARGET.CAPABILITY  += NetworkServices
    TARGET.EPOCHEAPSIZE = 0x20000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
