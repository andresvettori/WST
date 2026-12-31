add_library(wst_webui STATIC webui.cpp)
target_include_directories(wst_webui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wst_webui PUBLIC wst_core wst_ipc httplib::httplib bcrypt ole32 shell32 user32 winmm)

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
