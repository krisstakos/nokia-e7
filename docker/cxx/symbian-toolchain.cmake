# CMake toolchain for static libraries built against Open C and the hosted
# libstdc++ in nokia-cxx:
#   cmake -DCMAKE_TOOLCHAIN_FILE=/opt/symbian/cxx/symbian-toolchain.cmake ...
# The compilers are the sym-gcc/sym-g++ drivers, which add the Symbian flags
# themselves (see docker/cxx/sym-cc), so projects that overwrite
# CMAKE_CXX_FLAGS can't lose them. Only static libraries make sense here: the
# final link is done by qmake/elf2e32.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(SYMBIAN TRUE)

set(SYM_GCC  /opt/symbian/gcc)
set(SYM_EPOC /opt/symbian/sdk/epoc32)
set(SYM_CXXR /opt/symbian/cxx)

set(CMAKE_C_COMPILER   ${SYM_CXXR}/bin/sym-gcc)
set(CMAKE_CXX_COMPILER ${SYM_CXXR}/bin/sym-g++)
set(CMAKE_ASM_COMPILER ${SYM_CXXR}/bin/sym-gcc)
set(CMAKE_AR           ${SYM_GCC}/bin/arm-none-symbianelf-ar)
set(CMAKE_RANLIB       ${SYM_GCC}/bin/arm-none-symbianelf-ranlib)

# Open C's pthreads lack pthread_cancel/pthread_atfork, which FindThreads
# probes for; libpthread.dso is linked by the drivers anyway.
set(CMAKE_HAVE_LIBC_PTHREAD 1 CACHE INTERNAL "")

# Open C's zlib (libz.dso); packages built against it (libzip) look for it
set(ZLIB_INCLUDE_DIR ${SYM_EPOC}/include/stdapis CACHE PATH "")
set(ZLIB_LIBRARY ${SYM_EPOC}/release/armv5/lib/libz.dso CACHE FILEPATH "")

set(CMAKE_FIND_ROOT_PATH ${SYM_EPOC} ${SYM_CXXR})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
