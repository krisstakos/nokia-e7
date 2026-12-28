# Need For Speed II SE for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# The game is zaps166's NFSIISE: the C++ translation of the PC game (src/Cpp, git submodule
# NFSIISE-CPP) behind the wrapper's Glide->GLES2 layer, built by e7/Makefile.symbian
# (`make nfs2se-lib` in the nokia-e7 workspace) into build/nfs2se-e7/libnfs2se.a, with
# the SDL2 parts it needs replaced by e7/sdl_e7.c (--wrap). This project is the Qt frontend:
# fullscreen GLES2, touch buttons, tilt steering, QAudioOutput, vibra.
#
# Game data is not included: copy your own gamedata/ and fedata/ to E:\nfs2se together with
# the loose files of "Need For Speed II SE" (install.win, text.*), see README.E7.md.

TEMPLATE = app
TARGET   = NFSIISE
VERSION  = 4.7.71
include(../../common/e7pad/e7pad.pri)
DEFINES += E7PAD_GAME_BUILD
QT      += opengl multimedia
CONFIG  -= qt_quick

SOURCES += e7/qt/main.cpp e7/qt/e7_condvar.cpp e7/qt/e7_hdmi.cpp
HEADERS += e7/e7_host.h e7/qt/e7_hdmi.h
HEADERS += ../../common/gamevolume/gamevolume.h
INCLUDEPATH += e7

NFS_LIBDIR = $$PWD/../../build/nfs2se-e7
NFS_LIB    = $$NFS_LIBDIR/libnfs2se.a
CXXR       = /opt/symbian/cxx
!exists($$NFS_LIB):warning("$$NFS_LIB missing: run `make nfs2se-lib` first")
# the symbian spec turns every LIBS entry into -l:<entry>: search path + file name
LIBS += -L$$NFS_LIBDIR libnfs2se.a -L$$CXXR/lib libSDL2.a libsymcxx.a libgcc.a
PRE_TARGETDEPS += $$NFS_LIB

include(../../common/e7vibra/e7vibra.pri)
include(../../common/e7brightness/e7brightness.pri)

symbian {
    TARGET.UID3          = 0xE1A57040
    DEPLOYMENT.display_name = "NFS II SE"
    ICON                 = e7/nfs2se.svg
    # network: the game's TCP/UDP multiplayer; user-grantable, a self-signed package may ask for it
    TARGET.CAPABILITY    = LocalServices NetworkServices
    # This is the GUI stack. The game thread uses a separate native stack, and
    # the translated x86 stacks are allocated on the heap.
    TARGET.EPOCHEAPSIZE  = 0x400000 0x8000000
    TARGET.EPOCSTACKSIZE = 0x14000

    # accmonitor: HDMI cable detection (e7/qt/e7_hdmi.cpp)
    LIBS += -laccmonitor
    LIBS += -lsensrvclient -lsensrvutil
    LIBS += -lremconcoreapi -lremconinterfacebase
    LIBS += -llibGLESv2 -llibEGL -lhal -llibz -llibpthread -llibm -llibc -llibdl

    # the translated game is several MB of code: Qt's default -Tdata 0x400000 would overlap .text.
    # --wrap: SDL calls the phone's static SDL can't serve go to e7/sdl_e7.c; pthread_create gets
    # real stacks (e7/e7_threads.c); condition variables go through e7_condvar.cpp (Open C's
    # timed waits corrupt their queue)
    QMAKE_NFSIISE_LFLAGS = -Ttext 0x80000 -Tdata 0x8000000 \
        -u __wrap_pthread_create --wrap=pthread_create \
        --wrap=pthread_cond_init --wrap=pthread_cond_destroy --wrap=pthread_cond_wait \
        --wrap=pthread_cond_timedwait --wrap=pthread_cond_signal --wrap=pthread_cond_broadcast \
        --wrap=SDL_Init --wrap=SDL_InitSubSystem \
        --wrap=SDL_GL_SetAttribute --wrap=SDL_CreateWindow --wrap=SDL_DestroyWindow \
        --wrap=SDL_GetWindowSize --wrap=SDL_GL_GetDrawableSize --wrap=SDL_SetWindowFullscreen \
        --wrap=SDL_GetWindowFlags --wrap=SDL_SetWindowIcon --wrap=SDL_ShowCursor \
        --wrap=SDL_WarpMouseInWindow --wrap=SDL_GetTouchDeviceType \
        --wrap=SDL_GetMouseState --wrap=SDL_GetRelativeMouseState \
        --wrap=SDL_GL_CreateContext --wrap=SDL_GL_DeleteContext --wrap=SDL_GL_SetSwapInterval \
        --wrap=SDL_GL_SwapWindow --wrap=SDL_GL_GetProcAddress \
        --wrap=glViewport --wrap=glScissor --wrap=glGetIntegerv \
        --wrap=SDL_ShowSimpleMessageBox --wrap=SDL_ShowMessageBox \
        --wrap=SDL_OpenAudioDevice --wrap=SDL_PauseAudioDevice --wrap=SDL_CloseAudioDevice \
        --wrap=SDL_NumJoysticks --wrap=SDL_JoystickNameForIndex --wrap=SDL_JoystickPathForIndex \
        --wrap=SDL_JoystickOpen --wrap=SDL_JoystickClose --wrap=SDL_JoystickGetAttached \
        --wrap=SDL_JoystickName --wrap=SDL_JoystickNumAxes --wrap=SDL_JoystickNumButtons \
        --wrap=SDL_JoystickNumHats --wrap=SDL_JoystickGetAxis --wrap=SDL_JoystickGetButton \
        --wrap=SDL_JoystickGetHat --wrap=SDL_JoystickUpdate --wrap=SDL_JoystickEventState \
        --wrap=SDL_JoystickGetType --wrap=SDL_JoystickHasRumble --wrap=SDL_JoystickRumble \
        --wrap=SDL_NumHaptics --wrap=SDL_HapticOpenFromJoystick --wrap=SDL_HapticOpen \
        --wrap=SDL_HapticOpened --wrap=SDL_HapticName --wrap=SDL_HapticClose

    QMAKE_ELF2E32_FLAGS -= --fpu=softvfp
    QMAKE_ELF2E32_FLAGS += --fpu=vfpv2

    vendorinfo = "%{\"Me\"}" ":\"Me\""
    my_deployment.pkg_prerules = vendorinfo
    DEPLOYMENT += my_deployment
}
