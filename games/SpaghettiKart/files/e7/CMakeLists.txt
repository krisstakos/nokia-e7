# SpaghettiKart for the Nokia E7: builds libultraship and the game as static
# libraries with the nokia-cxx toolchain; the Qt app (e7/qt) links them.
# Configure inside nokia-cxx:
#   cmake -S sources/SpaghettiKart/e7 -B build/spaghettikart-e7 \
#         -DCMAKE_TOOLCHAIN_FILE=/opt/symbian/cxx/symbian-toolchain.cmake -DCMAKE_BUILD_TYPE=Release
# No ROM data is involved: mk64.o2r is made on a PC (see e7/README.md).
cmake_minimum_required(VERSION 3.26)
project(SpaghettiKartE7 LANGUAGES C CXX)

set(SK ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
include(FetchContent)

# ---- libultraship -------------------------------------------------------------
include(${SK}/libultraship/cmake/cvars.cmake)
# GLES2 renderer path (USE_GLES2, below); USE_OPENGLES means GLES3 upstream
set(USE_OPENGLES OFF CACHE BOOL "" FORCE)
set(EXCLUDE_MPQ_SUPPORT TRUE CACHE BOOL "")
set(INCLUDE_MPQ_SUPPORT OFF CACHE BOOL "" FORCE)
set(GFX_DEBUG_DISASSEMBLER OFF CACHE BOOL "" FORCE)
set(ENABLE_SCRIPTING OFF CACHE BOOL "" FORCE)
find_package(SDL2 REQUIRED)
set(SDL2_INCLUDE_DIRS ${SDL2_INCLUDE_DIRS})
add_subdirectory(${SK}/libultraship ${CMAKE_BINARY_DIR}/libultraship)
target_link_libraries(ImGui PUBLIC SDL2::SDL2-static)
# GLES2 renderer backend (no desktop GL loader); no shell to open URLs with
target_compile_definitions(ImGui PUBLIC IMGUI_IMPL_OPENGL_ES2 IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS IMGUI_IMPL_OPENGL_CLIENT_ARRAYS)
# the SDK's GLES2 headers + later Khronos typedefs (the profile build, e7/prof,
# points this at the copy in the repo)
set(E7_GLES2_INCLUDE /opt/symbian/cxx/include/symbian_gles2.h CACHE FILEPATH "")
target_compile_options(ImGui PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLES2_INCLUDE}>")
target_compile_options(libultraship PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLES2_INCLUDE}>")
# GL state shadow: answers glGet*/glIsEnabled from memory (e7_glshadow.c)
set(E7_GLSHADOW ${CMAKE_CURRENT_SOURCE_DIR}/glshadow/e7_glshadow.h)
target_compile_options(ImGui PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLSHADOW}>")
target_compile_options(libultraship PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLSHADOW}>")
target_link_libraries(libultraship PUBLIC SDL2::SDL2-static)
target_compile_definitions(libultraship PUBLIC TARGET_E7=1 USE_GLES2)
# There is no thread pointer on Symbian (no __aeabi_read_tp), so thread_local
# can't link. Its only users: stb's failure-reason string and BS::thread_pool's
# this_thread::get_index/get_pool (unused here), which become plain globals.
target_compile_definitions(stb PRIVATE STBI_NO_THREAD_LOCALS)
set_source_files_properties(${SK}/libultraship/src/ship/resource/ResourceManager.cpp
  TARGET_DIRECTORY libultraship PROPERTIES COMPILE_DEFINITIONS "thread_local=")

# ---- game -----------------------------------------------------------------------
file(GLOB ROOT_SRC CONFIGURE_DEPENDS
  ${SK}/src/*.c
  ${SK}/src/os/guLookAtF.c ${SK}/src/os/guPerspectiveF.c ${SK}/src/os/guMtxF2L.c
  ${SK}/src/os/guRotateF.c ${SK}/src/os/guOrthoF.c ${SK}/src/os/guScaleF.c
  ${SK}/src/os/guTranslateF.c ${SK}/src/os/guMtxCatF.c ${SK}/src/os/guMtxCatL.c
  ${SK}/src/os/guNormalize.c)
file(GLOB_RECURSE GAME_SRC CONFIGURE_DEPENDS
  ${SK}/src/buffers/*.c ${SK}/src/data/*.c ${SK}/src/debug/*.c ${SK}/src/ending/*.c
  ${SK}/src/racing/*.c ${SK}/src/audio/*.c ${SK}/src/port/*.c ${SK}/src/port/*.cpp
  ${SK}/src/mods/*.c ${SK}/src/mods/*.cpp ${SK}/assets/code/*.c ${SK}/courses/*.c
  ${SK}/src/engine/*.cpp ${SK}/src/engine/*.c
  ${SK}/src/enhancements/*.c ${SK}/src/enhancements/*.cpp)
list(APPEND GAME_SRC ${ROOT_SRC})
list(FILTER GAME_SRC EXCLUDE REGEX ".*\\.inc\\.c$")
list(FILTER GAME_SRC EXCLUDE REGEX ".*/src/debug/crash_screen_enhancement\\.c$")
# the in-game ROM extractor (Torch) can't run on the phone
list(FILTER GAME_SRC EXCLUDE REGEX ".*/src/port/GameExtractor\\.cpp$")
file(GLOB E7_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.c ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

add_library(spaghettikart STATIC ${GAME_SRC} ${E7_SRC})
target_include_directories(spaghettikart PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR} ${SK} ${SK}/include ${SK}/include/assets ${SK}/src
  ${SK}/libultraship/include ${SK}/libultraship/include/libultraship
  ${CMAKE_CURRENT_SOURCE_DIR}/shim)
# as upstream's cmake/SetFlags.cmake
target_compile_definitions(spaghettikart PRIVATE
  YAML_CPP_STATIC_DEFINE EXCLUDE_MPQ_SUPPORT TARGET_E7=1
  NDEBUG VERSION_US=1 ENABLE_RUMBLE=1 F3DEX_GBI=1 _LANGUAGE_C _USE_MATH_DEFINES
  CIMGUI_DEFINE_ENUMS_AND_STRUCTS NON_MATCHING=1 NON_EQUIVALENT=1 AVOID_UB=1
  SPAGHETTI_VERSION="1.0.0")
target_link_libraries(spaghettikart PRIVATE libultraship)
target_compile_options(spaghettikart PRIVATE
  -w -ffast-math
  "$<$<COMPILE_LANGUAGE:C>:-Wno-incompatible-pointer-types;-Wno-int-conversion;-Wno-implicit-function-declaration>"
  "$<$<COMPILE_LANGUAGE:CXX>:-fpermissive>")

# the Qt app owns main(); it calls the game's as spaghettikart_main()
set_source_files_properties(${SK}/src/port/Game.cpp PROPERTIES COMPILE_DEFINITIONS "main=spaghettikart_main")

# miniaudio (HMAS.cpp) needs a couple of POSIX bits Open C lacks
set_source_files_properties(${SK}/src/port/audio/HMAS.cpp PROPERTIES
  COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/miniaudio_e7.h")

# header-only/single-file dependencies the game pulls in upstream
set(DEPS ${CMAKE_BINARY_DIR}/_deps)
file(DOWNLOAD "https://raw.githubusercontent.com/Neargye/semver/refs/tags/v1.0.0-rc/include/semver.hpp"
     "${DEPS}/semver/semver.hpp")
FetchContent_Declare(dr_libs GIT_REPOSITORY https://github.com/mackron/dr_libs.git
                     GIT_TAG da35f9d6c7374a95353fd1df1d394d44ab66cf01)
FetchContent_MakeAvailable(dr_libs)
FetchContent_Declare(tomlplusplus GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git GIT_TAG v3.4.0)
FetchContent_MakeAvailable(tomlplusplus)
find_package(Ogg REQUIRED)
find_package(Vorbis REQUIRED)
target_include_directories(spaghettikart PRIVATE ${DEPS}/semver ${dr_libs_SOURCE_DIR})
target_link_libraries(spaghettikart PRIVATE tomlplusplus::tomlplusplus Vorbis::vorbisfile)

# ---- one archive for the Qt app ---------------------------------------------------
# The game and libultraship reference each other; qmake de-duplicates LIBS, so
# instead of listing them twice they are merged: ld rescans a single archive
# until nothing new resolves. Output: libspaghettikart_e7.a
set(E7_LIBS spaghettikart libultraship ImGui prism stb monocypher)
set(E7_ARCHIVE ${CMAKE_BINARY_DIR}/libspaghettikart_e7.a)
set(E7_MRI "create ${E7_ARCHIVE}\n")
foreach(lib ${E7_LIBS})
  string(APPEND E7_MRI "addlib $<TARGET_FILE:${lib}>\n")
endforeach()
string(APPEND E7_MRI "save\nend\n")
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/e7_merge.mri CONTENT "${E7_MRI}")
add_custom_command(OUTPUT ${E7_ARCHIVE}
  COMMAND ${CMAKE_COMMAND} -E rm -f ${E7_ARCHIVE}
  COMMAND ${CMAKE_AR} -M < ${CMAKE_BINARY_DIR}/e7_merge.mri
  DEPENDS ${E7_LIBS} ${CMAKE_BINARY_DIR}/e7_merge.mri
  COMMENT "Merging the E7 game libraries"
  VERBATIM)
add_custom_target(spaghettikart_e7 ALL DEPENDS ${E7_ARCHIVE})
