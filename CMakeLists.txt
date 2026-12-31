cmake_minimum_required(VERSION 3.21)

project(WST VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(WST_BUILD_TESTS "Build tests" ON)

include(CTest)
if(BUILD_TESTING)
    enable_testing()
endif()

find_package(SDL2 CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)

add_subdirectory(third_party/moira/Moira moira-build)
# Accesses are reported at their real cycle inside each instruction (needed for bus-slot alignment, palette timing, blitter).
target_compile_definitions(moira PUBLIC MOIRA_PRECISE_TIMING=true)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
# Munt libmt32emu (LGPL 2.1): Roland MT-32 emulation as a shared library next to the worker, loaded at run time only when midi.out is "mt32".
set(libmt32emu_SHARED ON CACHE BOOL "" FORCE)
set(libmt32emu_C_INTERFACE ON CACHE BOOL "" FORCE)
set(libmt32emu_CPP_INTERFACE OFF CACHE BOOL "" FORCE)
set(libmt32emu_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/munt/mt32emu munt-build EXCLUDE_FROM_ALL)
add_subdirectory(src/core)
add_subdirectory(src/ipc)
add_subdirectory(src/worker)
add_subdirectory(src/tray)
add_subdirectory(src/stexec)
