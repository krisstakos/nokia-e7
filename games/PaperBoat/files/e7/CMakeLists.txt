# PaperBoat for the Nokia E7: builds libultraship and the game as static
# libraries with the nokia-cxx toolchain; the Qt app (e7/qt) links them.
# Configure inside nokia-cxx:
#   cmake -S sources/PaperBoat/e7 -B build/paperboat-e7 \
#         -DCMAKE_TOOLCHAIN_FILE=/opt/symbian/cxx/symbian-toolchain.cmake -DCMAKE_BUILD_TYPE=Release
# No ROM data is involved: pm64.o2r is made on a PC (see e7/README.md).
cmake_minimum_required(VERSION 3.24)
project(PaperBoatE7 VERSION 1.0.3 LANGUAGES C CXX)

set(PB ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(LUS ${PB}/external/libultraship)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(FetchContent)

include(${PB}/cmake/paperboat-cvars.cmake)
# lus-cvars.cmake includes libultraship's cvars by a path relative to the repo root
file(READ ${PB}/cmake/lus-cvars.cmake LUS_CVARS)
string(REPLACE "external/libultraship/cmake/cvars.cmake" "${LUS}/cmake/cvars.cmake" LUS_CVARS "${LUS_CVARS}")
file(WRITE ${CMAKE_BINARY_DIR}/lus-cvars.cmake "${LUS_CVARS}")
include(${CMAKE_BINARY_DIR}/lus-cvars.cmake)

# ---- libultraship -------------------------------------------------------------
# GLES2 renderer path (USE_GLES2, below); USE_OPENGLES means GLES3 upstream
set(USE_OPENGLES OFF CACHE BOOL "" FORCE)
set(EXCLUDE_MPQ_SUPPORT TRUE CACHE BOOL "")
set(INCLUDE_MPQ_SUPPORT OFF CACHE BOOL "" FORCE)
set(GFX_DEBUG_DISASSEMBLER OFF CACHE BOOL "" FORCE)
set(ENABLE_SCRIPTING OFF CACHE BOOL "" FORCE)
set(DISABLE_DLL_LOADER ON CACHE BOOL "" FORCE)
find_package(SDL2 REQUIRED)
add_subdirectory(${LUS} ${CMAKE_BINARY_DIR}/libultraship)
target_link_libraries(ImGui PUBLIC SDL2::SDL2-static)
target_compile_definitions(ImGui PUBLIC IMGUI_IMPL_OPENGL_ES2 IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
set(E7_GLES2_INCLUDE /opt/symbian/cxx/include/symbian_gles2.h CACHE FILEPATH "")
target_compile_options(ImGui PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLES2_INCLUDE}>")
target_compile_options(ImGui PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/imgui_e7_prefix.h>")
target_compile_options(libultraship PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLES2_INCLUDE}>")
target_link_libraries(libultraship PUBLIC SDL2::SDL2-static)
target_compile_definitions(libultraship PUBLIC TARGET_E7=1 USE_GLES2)
# No thread pointer on Symbian (no __aeabi_read_tp): thread_local can't link.
target_compile_definitions(stb PRIVATE STBI_NO_THREAD_LOCALS)
set_source_files_properties(${LUS}/src/ship/resource/ResourceManager.cpp
  TARGET_DIRECTORY libultraship PROPERTIES COMPILE_DEFINITIONS "thread_local=")

# libultraship's own libultra (os*.cpp) duplicates the game's src/port/os.
# Desktop links the game objects directly, so those members never load; out of
# one merged archive they would (C tentative definitions pull them).
foreach(f os os_vi os_mesg os_vm os_time)
  set_source_files_properties(${LUS}/src/libultraship/libultra/${f}.cpp
    TARGET_DIRECTORY libultraship PROPERTIES HEADER_FILE_ONLY ON)
endforeach()

# ---- game (the source filters mirror ../CMakeLists.txt) -----------------------
set(PROJECT_BUILD_NAME "Mulberry Delta E7")
set(PROJECT_TEAM "Caladius")
execute_process(COMMAND git rev-parse --short=7 HEAD WORKING_DIRECTORY ${PB}
                OUTPUT_VARIABLE CMAKE_PROJECT_GIT_COMMIT_HASH OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
set(CMAKE_PROJECT_GIT_BRANCH "e7")
set(CMAKE_PROJECT_GIT_COMMIT_TAG "")
configure_file(${PB}/src/port/build.c.in ${CMAKE_BINARY_DIR}/build.c @ONLY)

file(GLOB_RECURSE GAME_SRC CONFIGURE_DEPENDS ${PB}/src/*.c ${PB}/src/*.cpp)
list(FILTER GAME_SRC EXCLUDE REGEX "\\.inc\\.c(pp)?$")
list(FILTER GAME_SRC EXCLUDE REGEX "/src/(port|os|boot)/")
list(FILTER GAME_SRC EXCLUDE REGEX "/src/effects/gfx/")
list(FILTER GAME_SRC EXCLUDE REGEX "unused_gfx\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/[^/]*_(jp|fr|es|de|en|en_de|pal|ique)\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/filemenu_selectlanguage\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/(npc_composer|npc_hint_dryite_companion|npc_hint_dryite|npc_merlee|npc_moustafa|npc_shop_owner)\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/kzn_19_anim[0-9]+\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/hos_10/narrator\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/battle/area/sam2/(dlist|vtx)\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX "/pra_02/entity\\.c$")

file(GLOB NUSYS_SRC CONFIGURE_DEPENDS ${PB}/src/os/nusys/*.c)
list(FILTER NUSYS_SRC EXCLUDE REGEX "/src/os/nusys/(nucontinit|nucontpakmgr|nupi|nugfxinit)")

file(GLOB_RECURSE PORT_SRC CONFIGURE_DEPENDS ${PB}/src/port/*.c ${PB}/src/port/*.cpp)
list(FILTER PORT_SRC EXCLUDE REGEX "\\.inc\\.c(pp)?$")
# the ROM extractor (Torch) can't run on the phone; no Android/web glue
list(FILTER PORT_SRC EXCLUDE REGEX "/src/port/(extractor|android|web)/")
list(FILTER PORT_SRC EXCLUDE REGEX "/src/port/build\\.c$")

file(GLOB E7_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.c ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

# -DE7_TRACE=ON: instrument the game's C files so a helper thread can write the
# last functions each thread entered to trace.txt (e7_trace.cpp); for finding
# where a thread dies on the phone/emulator, which has no debugger.
option(E7_TRACE "Function-entry trace ring buffers" OFF)
if(E7_TRACE)
  set(GAME_C_SRC ${GAME_SRC})
  list(FILTER GAME_C_SRC INCLUDE REGEX "\\.c$")
  list(APPEND GAME_C_SRC ${PORT_SRC} ${NUSYS_SRC})
  list(FILTER GAME_C_SRC INCLUDE REGEX "(\\.c$|/src/port/(os/|Game\\.cpp))")
  set_source_files_properties(${GAME_C_SRC} PROPERTIES COMPILE_OPTIONS "-finstrument-functions")
endif()

add_library(paperboat STATIC ${GAME_SRC} ${NUSYS_SRC} ${PORT_SRC} ${E7_SRC} ${CMAKE_BINARY_DIR}/build.c)

file(GLOB_RECURSE PB_ASSET_YAMLS CONFIGURE_DEPENDS ${PB}/assets/yaml/us/*.yaml ${PB}/assets/yaml/us/*.yml)
list(FILTER PB_ASSET_YAMLS EXCLUDE REGEX "/(config\\.yml|hashes\\.yaml)$")
list(LENGTH PB_ASSET_YAMLS PAPERBOAT_ASSET_YAML_COUNT)

target_compile_definitions(paperboat PRIVATE
  $<$<COMPILE_LANGUAGE:C>:_LANGUAGE_C>
  $<$<COMPILE_LANGUAGE:CXX>:_LANGUAGE_C_PLUS_PLUS>
  PORT MODERN_COMPILER VERSION=us VERSION_US F3DEX_GBI_2 __CTX__
  SPDLOG_ACTIVE_LEVEL=2 NDEBUG TARGET_E7=1 PAPERBOAT_NATIVE_FILE_DIALOG=0
  PAPERBOAT_ASSET_YAML_COUNT=${PAPERBOAT_ASSET_YAML_COUNT})
target_include_directories(paperboat PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${PB}/include ${PB}/include/libultra ${PB}/include/PR ${PB}/include/assets
  ${PB}/src/port ${PB}/src ${PB}
  ${LUS}/include ${LUS}/include/libultraship ${LUS}/src ${LUS}/extern)
target_link_libraries(paperboat PRIVATE libultraship)
target_compile_options(paperboat PRIVATE
  -w -ffast-math
  "$<$<COMPILE_LANGUAGE:C>:-Wno-implicit-function-declaration;-Wno-int-conversion;-Wno-incompatible-pointer-types;-Wno-error=return-mismatch>"
  "$<$<COMPILE_LANGUAGE:CXX>:-fpermissive>")

# the Qt app owns main(); it calls the game's as paperboat_main()
set_source_files_properties(${PB}/src/port/Game.cpp PROPERTIES COMPILE_DEFINITIONS "main=paperboat_main")

FetchContent_Declare(dr_libs GIT_REPOSITORY https://github.com/mackron/dr_libs.git
                     GIT_TAG da35f9d6c7374a95353fd1df1d394d44ab66cf01)
FetchContent_MakeAvailable(dr_libs)
target_include_directories(paperboat PRIVATE ${dr_libs_SOURCE_DIR})

# ---- paperboat.o2r: the port's own archive (fonts, shaders); no ROM data ----------
set(PB_PORT_O2R ${CMAKE_BINARY_DIR}/paperboat.o2r)
set(PB_STAGING ${CMAKE_BINARY_DIR}/port_staging)
file(GLOB_RECURSE PB_PORT_FILES CONFIGURE_DEPENDS ${PB}/port/* ${LUS}/src/fast/shaders/*)
add_custom_command(OUTPUT ${PB_PORT_O2R}
  COMMAND ${CMAKE_COMMAND} -E rm -rf ${PB_STAGING}
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${PB}/port ${PB_STAGING}
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${LUS}/src/fast/shaders ${PB_STAGING}/shaders
  COMMAND ${CMAKE_COMMAND} -E chdir ${PB_STAGING} ${CMAKE_COMMAND} -E tar cf ${PB_PORT_O2R} --format=zip -- .
  DEPENDS ${PB_PORT_FILES}
  COMMENT "Generating paperboat.o2r"
  VERBATIM)
add_custom_target(paperboat_o2r ALL DEPENDS ${PB_PORT_O2R})

# ---- one archive for the Qt app ---------------------------------------------------
# game and libultraship reference each other; merged so ld rescans one archive
set(E7_LIBS paperboat libultraship ImGui prism stb monocypher)
set(E7_ARCHIVE ${CMAKE_BINARY_DIR}/libpaperboat_e7.a)
set(E7_MRI "create ${E7_ARCHIVE}\n")
foreach(lib ${E7_LIBS})
  if(TARGET ${lib})
    string(APPEND E7_MRI "addlib $<TARGET_FILE:${lib}>\n")
  endif()
endforeach()
string(APPEND E7_MRI "save\nend\n")
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/e7_merge.mri CONTENT "${E7_MRI}")
add_custom_command(OUTPUT ${E7_ARCHIVE}
  COMMAND ${CMAKE_COMMAND} -E rm -f ${E7_ARCHIVE}
  COMMAND ${CMAKE_AR} -M < ${CMAKE_BINARY_DIR}/e7_merge.mri
  DEPENDS ${E7_LIBS} ${CMAKE_BINARY_DIR}/e7_merge.mri
  COMMENT "Merging the E7 game libraries"
  VERBATIM)
add_custom_target(paperboat_e7 ALL DEPENDS ${E7_ARCHIVE})
