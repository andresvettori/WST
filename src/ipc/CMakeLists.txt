add_library(wst_ipc INTERFACE)
target_include_directories(wst_ipc INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

if(BUILD_TESTING)
    add_executable(wst_phase_l_tests phase_l_tests.cpp)
    target_link_libraries(wst_phase_l_tests PRIVATE wst_ipc)
    add_test(NAME wst_phase_l COMMAND wst_phase_l_tests)
endif()
