# SpaghettiKart (Mario Kart 64 PC port, libultraship) for the Nokia E7.
#
# The game and libultraship are built with the nokia-cxx toolchain into one
# archive, build/spaghettikart-e7/libspaghettikart_e7.a (`make spaghettikart-lib`).
# This project is the Qt frontend: fullscreen GLES2 surface, touch + QWERTY
# input, QAudioOutput.
#
# No ROM data is in the package: mk64.o2r + spaghetti.o2r are made on a PC from
# your own ROM and copied to E:\data\SpaghettiKart (see e7/README.md).

TEMPLATE = app
TARGET   = SpaghettiKart
VERSION  = 4.7.48
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
DEFINES += E7_VER=$$replace(VERSION, "\\.", "_")   # for perf.log
QT      += opengl multimedia

SOURCES += e7/qt/main.cpp
HEADERS += e7/e7_frontend.h $$PWD/../../common/gamevolume/gamevolume.h

SK_LIBDIR = $$PWD/../../build/spaghettikart-e7
SK_LIB    = $$SK_LIBDIR/libspaghettikart_e7.a
CXXR      = /opt/symbian/cxx
!exists($$SK_LIB):warning("$$SK_LIB missing: run `make spaghettikart-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>: search path + file name
LIBS += -L$$SK_LIBDIR libspaghettikart_e7.a \
        -L$$CXXR/lib libtinyxml2.a libspdlog.a libzip.a libSDL2.a \
        libvorbisfile.a libvorbis.a libogg.a libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$SK_LIB

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

symbian {
    INCLUDEPATH += $$PWD/libultraship/include
    HEADERS += ../../common/e7pad/e7pad_n64.h
    TARGET.UID3          = 0xE1A57030
    # launcher caption; the binary, UID and data folder keep the old name
    DEPLOYMENT.display_name = "Mario Kart 64"
    ICON                 = e7/spaghettikart.svg
    TARGET.CAPABILITY    = LocalServices NetworkServices
    # textures, the o2r index and the game's own pools; the E7 has 256 MB
    TARGET.EPOCHEAPSIZE  = 0x400000 0x8000000
    # the game loop runs on the main thread
    TARGET.EPOCSTACKSIZE = 0x14000

    LIBS += -lremconcoreapi -lremconinterfacebase   # volume keys (common/gamevolume)
    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor -llibz -llibpthread -llibm -llibc -llibdl

    # ~6 MB of code: Qt's default -Tdata 0x400000 would overlap .text
    QMAKE_SpaghettiKart_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000 --wrap=osContGetReadData --wrap=e7vibra_pulse --wrap=pthread_create --wrap=malloc --wrap=free --wrap=realloc --wrap=calloc --wrap=pthread_mutex_lock --wrap=symcxx_clock_gettime --wrap=_ZN9__gnu_cxx18__exchange_and_addEPVii --wrap=_ZN9__gnu_cxx12__atomic_addEPVii --wrap=__atomic_load_8 --wrap=__atomic_store_8 --wrap=__atomic_exchange_8 --wrap=__atomic_compare_exchange_8 --wrap=__atomic_fetch_add_8 --wrap=__atomic_test_and_set --wrap=__atomic_exchange_1 --wrap=fread --wrap=read --wrap=fopen --wrap=open --wrap=stat --wrap=fseek --wrap=fseeko --wrap=lseek

    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
