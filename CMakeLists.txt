cmake_minimum_required(VERSION 3.20)
project(gta2_accessibility_mod LANGUAGES CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "GTA 2 is a 32-bit (x86) Windows executable. Configure with -A Win32 (MSVC) or -m32 (clang-cl).")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(dplayx SHARED
    src/gta2_access.cpp
    src/i18n.cpp
    src/logger.cpp
    src/audio_cues.cpp
    src/scanner.cpp
    src/autowalk.cpp
    src/autodrive.cpp
    src/autoaim.cpp
    src/buffers.cpp
    src/dplayx.def
)

set_target_properties(dplayx PROPERTIES
    OUTPUT_NAME "dplayx"
    PREFIX ""
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
)

target_compile_definitions(dplayx PRIVATE
    WIN32
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    target_compile_options(dplayx PRIVATE /W3 /O2 /EHsc)
endif()

target_link_libraries(dplayx PRIVATE
    kernel32
    user32
    advapi32
    winmm
)
