add_executable(wst-tray WIN32 main.cpp)
target_compile_definitions(wst-tray PRIVATE UNICODE _UNICODE)
target_link_libraries(wst-tray PRIVATE wst_ipc wst_core user32 shell32 advapi32)
