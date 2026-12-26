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
add_subdirectory(src/core)
add_subdirectory(src/ipc)
add_subdirectory(src/worker)
add_subdirectory(src/tray)
add_subdirectory(src/stexec)
