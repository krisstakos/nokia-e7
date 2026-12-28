# GoldenEye 007 PC port for the Nokia E7 (Symbian^3 / Anna / Belle).
#
# Builds the game + port layer as ONE static archive, libge007_e7.a, with the
# nokia-cxx toolchain; the Qt frontend (e7/qt, GoldenEye.pro at the repo root)
# links it into the .sis. Configure inside nokia-cxx:
#   cmake -S e7 -B <build> -DCMAKE_TOOLCHAIN_FILE=<repo>/e7/toolchain-e7.cmake \
#         -DCMAKE_BUILD_TYPE=Release
# (`make goldeneye-lib` in nokia-e7 does this.)
#
# Mirrors the source lists and flags of the top-level CMakeLists.txt (the PC
# build); that file is not touched. REGION_DEFS MUST match it (AGENTS.md rule 3).
cmake_minimum_required(VERSION 3.26)
project(ge007_e7 C CXX ASM)

set(GE ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(E7 ${CMAKE_CURRENT_SOURCE_DIR})
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)

set(ROMID "ntsc-final" CACHE STRING "ntsc-final (US), pal-final (EU), jpn-final (JP)")
if(ROMID STREQUAL "ntsc-final")
  set(VERSION_IS_PAL 0)
  set(ASSET_REGION "u")
  set(REGION_DEFS -DVERSION_US -DLANG_US -DREFRESH_NTSC
                  -DLEFTOVERDEBUG -DLEFTOVERSPECTRUM -DBUGFIX_R0 -DBYTEMATCH)
elseif(ROMID STREQUAL "pal-final")
  set(VERSION_IS_PAL 1)
  set(ASSET_REGION "e")
  set(REGION_DEFS -DVERSION_EU -DLANG_EU -DREFRESH_PAL
                  -DBUGFIX_R1 -DBUGFIX_R2 -DBYTEMATCH)
elseif(ROMID STREQUAL "jpn-final")
  set(VERSION_IS_PAL 0)
  set(ASSET_REGION "j")
  set(REGION_DEFS -DVERSION_JP -DLANG_JP -DREFRESH_NTSC
                  -DBUGFIX_R1 -DLEFTOVERDEBUG -DLEFTOVERSPECTRUM -DBYTEMATCH)
else()
  message(FATAL_ERROR "Unknown ROMID: ${ROMID}")
endif()

# ---- generated headers (same templates as the PC build) -----------------------
execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${GE}
  OUTPUT_VARIABLE VERSION_HASH OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT VERSION_HASH)
  set(VERSION_HASH "unknown")
endif()
set(VERSION_CODENAME "larkspur")
set(GE007_VERSION "0.5.0-e7")
set(ORIGIN_URL "https://github.com/jkdansereau/goldeneye-pc-port")
set(TARGET_PLATFORM "armv6-symbian")
configure_file(${GE}/port/include/versioninfo.h.in ${CMAKE_BINARY_DIR}/port/include/versioninfo.h @ONLY)
# the decomp ships its own libc headers; the port reaches the host ones by path
# (the e7/prof headless build points these at glibc + its own zlib/SDL2)
set(STDAPIS /opt/symbian/sdk/epoc32/include/stdapis CACHE PATH "Open C headers")
set(E7_HOST_STDDEF_H ${STDAPIS}/stddef.h CACHE FILEPATH "the toolchain's <stddef.h>")
set(E7_ZLIB_H        ${STDAPIS}/zlib.h   CACHE FILEPATH "zlib.h")
set(E7_SDL2_INCLUDE  /opt/symbian/cxx/include/SDL2 CACHE PATH "SDL2 headers")
set(PORT_HOST_STRING_H  ${STDAPIS}/string.h)
set(PORT_HOST_SCHED_H   ${STDAPIS}/sched.h)
set(PORT_HOST_STDLIB_H  ${STDAPIS}/stdlib.h)
set(PORT_HOST_STDDDEF_H ${E7_HOST_STDDEF_H})
set(PORT_REAL_ZLIB_H    ${E7_ZLIB_H})
foreach(h hoststring hostsched hoststdlib hoststddef realzlib)
  configure_file(${GE}/port/include/${h}.h.in ${CMAKE_BINARY_DIR}/port/include/${h}.h @ONLY)
endforeach()

# ---- flags ----------------------------------------------------------------------
# DRAM arena: one view, no KSEG0 mirror (Symbian can't map 0x80000000, ROM
# space there). K0 == V1; the one live `x | 0x80000000` rebuild (title.c, a
# G_VTX address) is mapped back in fast3d's seg_addr (D573, e7/README.md). The
# values are inside the disconnected chunk e7/e7_mem.cpp reserves.
set(E7_DRAM_BASE 0x20000000 CACHE STRING "E7 DRAM arena (V1 == K0)")
# The ROM ("cart") is moved next to the arena: one reservation then covers
# both, and nothing below 0x10000000 is needed (the phone's own data, heap and
# stacks live there). The absolute asset symbols are relocated to match.
set(E7_CART_BASE 0x30000000 CACHE STRING "E7 cart base (0xN0000000)")
add_compile_definitions(
  PORT=1 _LANGUAGE_C=1 AVOID_UB=1 PAL=${VERSION_IS_PAL}
  TARGET_E7=1 PLATFORM_E7=1
  PORT_DRAM_V1_BASE=${E7_DRAM_BASE} PORT_DRAM_K0_BASE=${E7_DRAM_BASE}
  PORT_CART_BASE=${E7_CART_BASE})
add_compile_options(${REGION_DEFS})
add_compile_options(
  -fno-strict-aliasing -funsigned-char -fwrapv
  -include versioninfo.h
  -fno-stack-protector
  -w
  # the PC build's warnings-as-errors exemptions; GCC 14 makes these errors
  -Wno-error=int-conversion -Wno-error=incompatible-pointer-types
  -Wno-error=implicit-function-declaration
  "$<$<COMPILE_LANGUAGE:C>:-fplan9-extensions;-fpermissive>")

include_directories(
  ${E7}/shim
  ${GE}/port/shim ${GE} ${GE}/include ${GE}/include/PR ${GE}/src ${GE}/src/game
  ${GE}/src/libultra ${GE}/src/libultra/audio
  ${GE}/port/include ${CMAKE_BINARY_DIR}/port/include
  ${GE}/port/fast3d)
include_directories(SYSTEM ${E7_SDL2_INCLUDE})

# ---- sources (as the PC build) ------------------------------------------------------
file(GLOB_RECURSE SRC_PORT   ${GE}/port/src/*.c)
file(GLOB_RECURSE SRC_FAST3D ${GE}/port/fast3d/*.cpp ${GE}/port/fast3d/glad/*.c)
# E7 replacements: the window backend (Qt owns the GLES2 surface), the HTTPS
# update check (no networking), the DRAM/ROM mapping (no fixed-address mmap)
list(REMOVE_ITEM SRC_FAST3D ${GE}/port/fast3d/gfx_sdl2.cpp)
list(REMOVE_ITEM SRC_PORT ${GE}/port/src/updatecheck.c)

file(GLOB_RECURSE SRC_GAME ${GE}/src/game/*.c)
list(REMOVE_ITEM SRC_GAME ${GE}/src/game/decompress.c ${GE}/src/game/zlib.c)
file(GLOB SRC_LIBAUDIO         ${GE}/src/libultra/audio/*.c)
# yields while the player is busy (e7/e7_cspgetstate.c, part of SRC_E7)
list(REMOVE_ITEM SRC_LIBAUDIO ${GE}/src/libultra/audio/cspgetstate.c)
file(GLOB SRC_LIBULTRARE_AUDIO ${GE}/src/libultrare/audio/*.c)
file(GLOB SRC_GU               ${GE}/src/libultra/gu/*.c)
set(SRC_MISC
  ${GE}/src/libultrare/io/vitbl.c
  ${GE}/src/libultrare/libc/xprintf.c ${GE}/src/libultra/libc/xlitob.c ${GE}/src/libultra/libc/xldtob.c
  ${GE}/assets/font_chardatae.c ${GE}/assets/font_chardataj.c ${GE}/assets/font_dl.c
  ${GE}/assets/oddtextures.c ${GE}/assets/rarewarelogo.c)
foreach(f init sched audi snd music joy fr stacks boss mema memp deb debugmenu
          speed_graph token str sprintf ramrom)
  list(APPEND SRC_MISC ${GE}/src/${f}.c)
endforeach()
# romassets_<r>.s with every cart address moved from 0x1xxxxxxx to E7_CART_BASE
string(REGEX MATCH "^0x([1-7])0000000$" _cart_ok "${E7_CART_BASE}")
set(_cart_nibble "${CMAKE_MATCH_1}")
if(NOT _cart_ok)
  message(FATAL_ERROR "E7_CART_BASE must be 0xN0000000 with N in 1..7")
endif()
set(_romassets_in ${GE}/port/src/romassets_${ASSET_REGION}.s)
set(_romassets_e7 ${CMAKE_BINARY_DIR}/romassets_${ASSET_REGION}_e7.s)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_romassets_in})
file(READ ${_romassets_in} _ra)
string(REGEX REPLACE "(\\.set [A-Za-z0-9_]+, 0x)1" "\\1${_cart_nibble}" _ra "${_ra}")
file(WRITE ${_romassets_e7}.tmp "${_ra}")
configure_file(${_romassets_e7}.tmp ${_romassets_e7} COPYONLY)
set(SRC_ASM ${_romassets_e7} ${GE}/port/src/dram_syms.S)

file(GLOB SRC_E7 ${E7}/*.c ${E7}/*.cpp)
# E7PROF: the headless ARMv6 Linux build that e7/prof/run.sh profiles under
# qemu-arm -cpu arm1136. Same game + port code and code generation; the two
# Symbian-only files (RChunk memory map, RThread register dump) are replaced
# by e7/prof/prof_host.cpp.
option(E7PROF "headless qemu profile build (e7/prof)" OFF)
if(E7PROF)
  list(REMOVE_ITEM SRC_E7 ${E7}/e7_mem.cpp ${E7}/e7_diag.cpp)
  add_compile_definitions(E7PROF=1)
endif()

add_library(ge007 STATIC
  ${SRC_GAME} ${SRC_PORT} ${SRC_FAST3D} ${SRC_LIBAUDIO} ${SRC_LIBULTRARE_AUDIO}
  ${SRC_GU} ${SRC_MISC} ${SRC_ASM} ${SRC_E7})
# the Qt app owns main(); it starts the game through ge007_main()
set_source_files_properties(${GE}/port/src/main.c PROPERTIES COMPILE_DEFINITIONS "main=ge007_main")
# No thread pointer on Symbian (no __aeabi_read_tp), so TLS can't link. The one
# user is input.c's key-name fallback buffer (written and read on one thread
# at a time: the config writer / options UI); a plain static there.
set_source_files_properties(${GE}/port/src/input.c PROPERTIES COMPILE_DEFINITIONS "_Thread_local=")

# ---- one archive for the Qt app ---------------------------------------------------
set(E7_ARCHIVE ${CMAKE_BINARY_DIR}/libge007_e7.a)
add_custom_command(OUTPUT ${E7_ARCHIVE}
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:ge007> ${E7_ARCHIVE}
  DEPENDS ge007 VERBATIM)
add_custom_target(ge007_e7 ALL DEPENDS ${E7_ARCHIVE})
