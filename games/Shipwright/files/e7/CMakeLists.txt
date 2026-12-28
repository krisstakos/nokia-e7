# Ship of Harkinian for the Nokia E7: builds libultraship and the game as
# static libraries with the nokia-cxx toolchain; the Qt app (e7/qt) links them.
# Configure inside nokia-cxx:
#   cmake -S sources/Shipwright/e7 -B build/shipwright-e7 \
#         -DCMAKE_TOOLCHAIN_FILE=/opt/symbian/cxx/symbian-toolchain.cmake -DCMAKE_BUILD_TYPE=Release
# No ROM data is involved: oot.o2r is made on a PC (see e7/README.md).
cmake_minimum_required(VERSION 3.24)
project(Ship VERSION 9.3.1 LANGUAGES C CXX)

set(SW ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(SOH ${SW}/soh)
set(LUS ${SW}/libultraship)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(FetchContent)

include(${SW}/CMake/soh-cvars.cmake)
# lus-cvars.cmake includes libultraship's cvars by a path relative to the repo root
file(READ ${SW}/CMake/lus-cvars.cmake LUS_CVARS)
string(REPLACE "\"libultraship/cmake/cvars.cmake\"" "\"${LUS}/cmake/cvars.cmake\"" LUS_CVARS "${LUS_CVARS}")
file(WRITE ${CMAKE_BINARY_DIR}/lus-cvars.cmake "${LUS_CVARS}")
include(${CMAKE_BINARY_DIR}/lus-cvars.cmake)

set(SPDLOG_LEVEL_TRACE 0)
set(SPDLOG_LEVEL_WARN 3)
set(SPDLOG_LEVEL_OFF 6)
set(SPDLOG_MIN_CUTOFF SPDLOG_LEVEL_WARN CACHE STRING "")

# the game is not built with fast-math upstream: its physics and RNG depend on exact floats
add_compile_options(-fno-fast-math -ffp-contract=off)
add_compile_definitions(CONTROLLERBUTTONS_T=uint32_t)

# ---- libultraship -------------------------------------------------------------
# GLES2 renderer path (USE_GLES2, below); USE_OPENGLES means GLES3 upstream
set(USE_OPENGLES OFF CACHE BOOL "" FORCE)
set(INCLUDE_MPQ_SUPPORT OFF CACHE BOOL "" FORCE)
set(GFX_DEBUG_DISASSEMBLER OFF CACHE BOOL "" FORCE)
set(ENABLE_SCRIPTING OFF CACHE BOOL "" FORCE)
set(DISABLE_DLL_LOADER ON CACHE BOOL "" FORCE)
set(GBI_UCODE F3DEX_GBI_2 CACHE STRING "" FORCE)
find_package(SDL2 REQUIRED)
add_subdirectory(${LUS} ${CMAKE_BINARY_DIR}/libultraship)
target_link_libraries(ImGui PUBLIC SDL2::SDL2-static)
target_compile_definitions(ImGui PUBLIC IMGUI_IMPL_OPENGL_ES2 IMGUI_IMPL_OPENGL_CLIENT_ARRAYS IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
set(E7_GLES2_INCLUDE /opt/symbian/cxx/include/symbian_gles2.h CACHE FILEPATH "")
# GL state shadow: answers glGet*/glIsEnabled from memory (e7_glshadow.c)
set(E7_GLSHADOW ${CMAKE_CURRENT_SOURCE_DIR}/glshadow/e7_glshadow.h)
target_compile_options(ImGui PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLES2_INCLUDE}>")
target_compile_options(ImGui PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/imgui_e7_prefix.h>")
target_compile_options(ImGui PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLSHADOW}>")
target_compile_options(libultraship PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLES2_INCLUDE}>" -w)
target_compile_options(libultraship PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${E7_GLSHADOW}>")
target_link_libraries(libultraship PUBLIC SDL2::SDL2-static)
target_compile_definitions(libultraship PUBLIC TARGET_E7=1 USE_GLES2)
# No thread pointer on Symbian (no __aeabi_read_tp): thread_local can't link.
target_compile_definitions(stb PRIVATE STBI_NO_THREAD_LOCALS)
set_source_files_properties(${LUS}/src/ship/resource/ResourceManager.cpp
  TARGET_DIRECTORY libultraship PROPERTIES COMPILE_DEFINITIONS "thread_local=")

# ---- game (the source filters mirror ../soh/CMakeLists.txt) -------------------
set(PROJECT_NAME soh)
set(PROJECT_BUILD_NAME "Dewey Bravo E7")
set(PROJECT_TEAM "github.com/harbourmasters")
execute_process(COMMAND git rev-parse --short=7 HEAD WORKING_DIRECTORY ${SW}
                OUTPUT_VARIABLE CMAKE_PROJECT_GIT_COMMIT_HASH OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
set(CMAKE_PROJECT_GIT_BRANCH "e7")
set(CMAKE_PROJECT_GIT_COMMIT_TAG "")
configure_file(${SOH}/src/boot/build.c.in ${CMAKE_BINARY_DIR}/build.c @ONLY)

file(GLOB_RECURSE SOH_SRC CONFIGURE_DEPENDS ${SOH}/soh/*.c ${SOH}/soh/*.cpp)
# the ROM extractor (Torch) can't run on the phone; no speech synthesizer
list(FILTER SOH_SRC EXCLUDE REGEX "/soh/soh/Extractor/")
list(FILTER SOH_SRC EXCLUDE REGEX "/soh/soh/Enhancements/speechsynthesizer/(Darwin|SAPI|ESpeak)")

file(GLOB_RECURSE SRC_SRC CONFIGURE_DEPENDS ${SOH}/src/*.c)
list(FILTER SRC_SRC EXCLUDE REGEX "/src/(dmadata|elf_message)/")
list(FILTER SRC_SRC EXCLUDE REGEX "/src/libultra/(io|libc|os|rmon)/")
list(FILTER SRC_SRC EXCLUDE REGEX "/src/libultra/gu/(cosf|lookat|lookathil|perspective|position|sinf|sqrtf|us2dex)\\.c$")
list(FILTER SRC_SRC EXCLUDE REGEX "/src/boot/build\\.c$")
list(APPEND SRC_SRC ${SOH}/src/libultra/libc/sprintf.c)

file(GLOB E7_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.c ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

# -DE7_TRACE=ON: instrument the game's C files so a helper thread can write the
# last functions each thread entered to trace.txt (e7_trace.cpp); for finding
# where a thread dies on the phone/emulator, which has no debugger.
option(E7_TRACE "Function-entry trace ring buffers" OFF)
if(E7_TRACE)
  set_source_files_properties(${SRC_SRC} PROPERTIES COMPILE_OPTIONS "-finstrument-functions")
endif()

add_library(soh STATIC ${SOH_SRC} ${SRC_SRC} ${E7_SRC} ${CMAKE_BINARY_DIR}/build.c)

# No thread pointer on Symbian: the only thread_local in the game's objects is
# the thread pool header's (BS::this_thread, SaveManager.cpp), which only answers
# "which pool thread am I"; plain globals are fine there.
target_compile_definitions(soh PRIVATE
  "$<$<COMPILE_LANGUAGE:CXX>:thread_local=>"
  F3DEX_GBI_2 NDEBUG TARGET_E7=1
  SPDLOG_ACTIVE_LEVEL=${SPDLOG_MIN_CUTOFF}
  LOG_LEVEL_GAME_PRINTS=${SPDLOG_LEVEL_OFF})
target_include_directories(soh PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${SOH}/include ${SOH}/src ${SOH}/assets ${SOH}
  ${LUS}/include ${LUS}/include/libultraship ${LUS}/src ${LUS}/extern)
target_link_libraries(soh PRIVATE libultraship)
target_compile_options(soh PRIVATE
  -w
  "$<$<COMPILE_LANGUAGE:C>:-Wno-implicit-function-declaration;-Wno-implicit-int;-Wno-int-conversion;-Wno-incompatible-pointer-types>"
  "$<$<COMPILE_LANGUAGE:CXX>:-fpermissive>")

# the Qt app owns main(); it calls the game's as soh_main()
set_source_files_properties(${SOH}/src/code/main.c PROPERTIES COMPILE_DEFINITIONS "main=soh_main")

FetchContent_Declare(dr_libs GIT_REPOSITORY https://github.com/mackron/dr_libs.git
                     GIT_TAG da35f9d6c7374a95353fd1df1d394d44ab66cf01)
FetchContent_MakeAvailable(dr_libs)
target_include_directories(soh PRIVATE ${dr_libs_SOURCE_DIR})

# soh.o2r (the port's own assets and shaders, no ROM data) is made by the host
# tools (make shipwright-o2r) and installed with the app.

# ---- one archive for the Qt app ---------------------------------------------------
# game and libultraship reference each other; merged so ld rescans one archive
set(E7_LIBS soh libultraship ImGui prism stb monocypher)
set(E7_ARCHIVE ${CMAKE_BINARY_DIR}/libshipwright_e7.a)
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
add_custom_target(shipwright_e7 ALL DEPENDS ${E7_ARCHIVE})
