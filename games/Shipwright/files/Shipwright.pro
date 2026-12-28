# Ship of Harkinian (Ocarina of Time PC port, libultraship) for the Nokia E7.
#
# The game and libultraship are built with the nokia-cxx toolchain into one
# archive, build/shipwright-e7/libshipwright_e7.a (`make shipwright-lib`).
# This project is the Qt frontend: fullscreen GLES2 surface, touch + QWERTY
# input, QAudioOutput, HDMI TV-out handling.
#
# No ROM data is in the package: oot.o2r is made on a PC from your own ROM
# and copied to E:\data\Shipwright (see e7/README.md). soh.o2r (the port's own
# assets and shaders, built by `make shipwright-o2r`) is installed with the app.

TEMPLATE = app
TARGET   = Shipwright
VERSION  = 4.7.23
DEFINES += E7_VER=$$replace(VERSION, "\\.", "_")   # for perf.log
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia

SOURCES += e7/qt/main.cpp e7/qt/e7_condvar.cpp
HEADERS += e7/e7_frontend.h $$PWD/../../common/gamevolume/gamevolume.h

SW_LIBDIR = $$PWD/../../build/shipwright-e7
SW_LIB    = $$SW_LIBDIR/libshipwright_e7.a
SW_O2R    = $$PWD/../../build/soh-tools/soh/soh.o2r
CXXR      = /opt/symbian/cxx
!exists($$SW_LIB):warning("$$SW_LIB missing: run `make shipwright-lib` first")
!exists($$SW_O2R):warning("$$SW_O2R missing: run `make shipwright-o2r` first")
# the symbian spec turns every LIBS entry into -l:<entry>: search path + file name
LIBS += -L$$SW_LIBDIR libshipwright_e7.a \
        -L$$CXXR/lib libvorbisfile.a libvorbis.a libogg.a \
        libtinyxml2.a libspdlog.a libzip.a libSDL2.a libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$SW_LIB

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

symbian {
    INCLUDEPATH += $$PWD/libultraship/include
    HEADERS += ../../common/e7pad/e7pad_n64.h
    DEFINES += CONTROLLERBUTTONS_T=uint32_t
    TARGET.UID3          = 0xE1A57032
    # launcher caption; the binary, UID and data folder keep the old name
    DEPLOYMENT.display_name = "Ocarina of Time"
    ICON                 = e7/shipwright.svg
    TARGET.CAPABILITY    = LocalServices NetworkServices
    # textures, the o2r index and the game's heaps; the E7 has 256 MB
    TARGET.EPOCHEAPSIZE  = 0x400000 0x8000000
    # the game logic and the renderer run on the main thread
    TARGET.EPOCSTACKSIZE = 0x14000

    LIBS += -lremconcoreapi -lremconinterfacebase   # volume keys (common/gamevolume)
    LIBS += -llibGLESv2 -llibEGL -lhal -laccmonitor -llibz -llibpthread -llibm -llibc -llibdl

    # several MB of code: Qt's default -Tdata 0x400000 would overlap .text
    QMAKE_Shipwright_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000 --wrap=osContGetReadData --wrap=pthread_create \
        --wrap=pthread_cond_init --wrap=pthread_cond_destroy --wrap=pthread_cond_wait \
        --wrap=pthread_cond_timedwait --wrap=pthread_cond_signal --wrap=pthread_cond_broadcast \
        --wrap=e7vibra_motor --wrap=malloc --wrap=free --wrap=realloc --wrap=calloc --wrap=pthread_mutex_lock --wrap=symcxx_clock_gettime --wrap=_ZN9__gnu_cxx18__exchange_and_addEPVii --wrap=_ZN9__gnu_cxx12__atomic_addEPVii --wrap=__atomic_load_8 --wrap=__atomic_store_8 --wrap=__atomic_exchange_8 --wrap=__atomic_compare_exchange_8 --wrap=__atomic_fetch_add_8 --wrap=__atomic_test_and_set --wrap=__atomic_exchange_1 --wrap=fread --wrap=read --wrap=fopen --wrap=open --wrap=stat --wrap=fseek --wrap=fseeko --wrap=lseek \
        --wrap=sinf --wrap=cosf --wrap=sqrtf --wrap=sqrt

    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    # the port's own archive (no game data) into the app's private folder;
    # the frontend copies it next to oot.o2r
    port_o2r.sources = $$SW_O2R
    port_o2r.path    = .
    DEPLOYMENT += port_o2r

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
