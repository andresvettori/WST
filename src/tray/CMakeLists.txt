add_library(wst_webui STATIC webui.cpp scraper_win.cpp)

# Identity of this program for ScreenScraper (see docs/config.md, Library): from scraper-dev.cmake (local, git-ignored) or the environment (CI secrets).
if(EXISTS ${CMAKE_SOURCE_DIR}/scraper-dev.cmake)
    include(${CMAKE_SOURCE_DIR}/scraper-dev.cmake)
endif()
if(NOT WST_SS_DEVID AND DEFINED ENV{WST_SS_DEVID})
    set(WST_SS_DEVID "$ENV{WST_SS_DEVID}")
    set(WST_SS_DEVPASSWORD "$ENV{WST_SS_DEVPASSWORD}")
endif()
if(WST_SS_DEVID AND WST_SS_DEVPASSWORD)
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/scraper_dev.h.in ${CMAKE_BINARY_DIR}/generated/scraper_dev.h @ONLY)
    target_include_directories(wst_webui PRIVATE ${CMAKE_BINARY_DIR}/generated)
else()
    message(STATUS "ScreenScraper identity not set: the library will not fetch covers in this build")
endif()
target_include_directories(wst_webui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wst_webui PUBLIC wst_core wst_ipc httplib::httplib bcrypt ole32 shell32 user32 winmm winhttp crypt32)

add_executable(wst-tray WIN32 main.cpp)
target_compile_definitions(wst-tray PRIVATE UNICODE _UNICODE)
target_link_libraries(wst-tray PRIVATE wst_webui user32 shell32 advapi32)

# The UI is plain files next to the executable (editable without rebuilding).
add_custom_command(TARGET wst-tray POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/ui $<TARGET_FILE_DIR:wst-tray>/ui)

if(BUILD_TESTING)
    add_executable(wst_phase_m_tests phase_m_tests.cpp)
    target_link_libraries(wst_phase_m_tests PRIVATE wst_webui)
    add_test(NAME wst_phase_m COMMAND wst_phase_m_tests)
endif()

add_executable(wst_webui_dev webui_dev.cpp)
target_link_libraries(wst_webui_dev PRIVATE wst_webui)
