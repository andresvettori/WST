add_executable(worker
    main.cpp
    win_clip_image.cpp
)

target_compile_definitions(worker PRIVATE SDL_MAIN_HANDLED)
target_link_libraries(worker PRIVATE SDL2::SDL2 wst_core wst_ipc ole32 windowscodecs gdi32 user32)
