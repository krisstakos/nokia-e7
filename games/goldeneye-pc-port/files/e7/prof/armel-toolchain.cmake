# CMake toolchain for the headless E7 profile build (e7/prof/run.sh): the
# phone's code generation (nokia-cxx's sym-gcc: ARMv6, VFP, softfp, ARM mode,
# signed char) for arm-linux-gnueabi, so the result runs under qemu-arm.
# CMAKE_SYSTEM_NAME stays Generic like the Symbian toolchain.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(UNIX TRUE)

set(CMAKE_C_COMPILER   arm-linux-gnueabi-gcc)
set(CMAKE_CXX_COMPILER arm-linux-gnueabi-g++)
set(CMAKE_ASM_COMPILER arm-linux-gnueabi-gcc)
set(CMAKE_AR           arm-linux-gnueabi-ar)
set(CMAKE_RANLIB       arm-linux-gnueabi-ranlib)

set(E7PROF_ARCH "-march=armv6 -mfpu=vfp -mfloat-abi=softfp -marm -fsigned-char")
set(CMAKE_C_FLAGS_INIT   "${E7PROF_ARCH}")
set(CMAKE_CXX_FLAGS_INIT "${E7PROF_ARCH}")
set(CMAKE_ASM_FLAGS_INIT "${E7PROF_ARCH}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
# only the archive is built here; skip CMake's "can it link" probe
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_FIND_ROOT_PATH /usr/arm-linux-gnueabi)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
