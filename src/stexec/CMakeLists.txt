add_library(wst_assoc STATIC assoc.cpp)
target_include_directories(wst_assoc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(wst_assoc PUBLIC advapi32 shell32)

add_executable(stexec WIN32 main.cpp)
target_compile_definitions(stexec PRIVATE UNICODE _UNICODE)
target_link_libraries(stexec PRIVATE wst_assoc user32 shell32)

if(BUILD_TESTING)
    add_executable(wst_phase_k_tests phase_k_tests.cpp)
    target_link_libraries(wst_phase_k_tests PRIVATE wst_assoc)
    add_test(NAME wst_phase_k COMMAND wst_phase_k_tests)
endif()
