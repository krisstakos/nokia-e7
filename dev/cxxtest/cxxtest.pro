# Self-test for the hosted GCC 14 libstdc++ (build/cxx): the core is built by
# core/Makefile against it, this Qt app links it in and shows the results.
TEMPLATE = app
TARGET   = cxxtest
SOURCES += main.cpp

CXXR = /opt/symbian/cxx
LIBS += -L$$PWD/build libcxxcore.a -L$$CXXR/lib libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$PWD/build/libcxxcore.a

symbian {
    TARGET.UID3          = 0xE1A57020
    TARGET.CAPABILITY    =
    TARGET.EPOCHEAPSIZE  = 0x100000 0x2000000
    TARGET.EPOCSTACKSIZE = 0x14000
    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2
    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
