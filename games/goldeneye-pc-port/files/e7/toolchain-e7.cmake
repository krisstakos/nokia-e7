# nokia-cxx's toolchain, with C compiled by e7/ge-cc (no C++ prefix header).
include(/opt/symbian/cxx/symbian-toolchain.cmake)
set(CMAKE_C_COMPILER   ${CMAKE_CURRENT_LIST_DIR}/ge-cc)
set(CMAKE_ASM_COMPILER ${CMAKE_CURRENT_LIST_DIR}/ge-cc)
