# CMake toolchain for the headless E7 profile build: the same ARMv6 + VFP code
# generation as the phone (docker/cxx/sym-cc), but for arm-linux-gnueabi so the
# result runs under qemu-arm. CMAKE_SYSTEM_NAME stays Generic like the Symbian
# toolchain, so libultraship takes the same (non-desktop) code paths.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(UNIX TRUE)

set(CMAKE_C_COMPILER   arm-linux-gnueabi-gcc)
set(CMAKE_CXX_COMPILER arm-linux-gnueabi-g++)
set(CMAKE_AR           arm-linux-gnueabi-ar)
set(CMAKE_RANLIB       arm-linux-gnueabi-ranlib)

# E7PROF: the section markers + headless hooks in the game and libultraship
set(E7PROF_ARCH "-march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char -DE7PROF")
set(CMAKE_C_FLAGS_INIT   "${E7PROF_ARCH}")
set(CMAKE_CXX_FLAGS_INIT "${E7PROF_ARCH}")
# CMake's "can it link" checks: static, like the final binary
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")

set(SKPROF_PREFIX /work/build/skprof/prefix)
set(CMAKE_FIND_ROOT_PATH ${SKPROF_PREFIX} /usr/arm-linux-gnueabi)
set(CMAKE_PREFIX_PATH ${SKPROF_PREFIX})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
