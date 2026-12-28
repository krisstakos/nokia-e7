# Test harness for firmware/lockscreen: opens SecUi's own lock-code dialog
# (CCodeQueryDialog, the one shown at boot on an encrypted phone) on demand,
# so the restyled overlay can be checked without rebooting into the query.
TEMPLATE = app
TARGET   = lockprobe
SOURCES += main.cpp
symbian {
    TARGET.UID3 = 0xE1A570C9
    TARGET.CAPABILITY += ReadUserData
    LIBS += -leikdlg -leikcore -lcone -lavkon -lefsrv -lbafl -lcentralrepository
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
