add_executable(worker
    main.cpp
    win_clip_image.cpp
    win_gem_player.cpp
    win_midi.cpp
)

target_compile_definitions(worker PRIVATE SDL_MAIN_HANDLED)
target_link_libraries(worker PRIVATE SDL2::SDL2 wst_core wst_ipc ole32 windowscodecs gdi32 user32 winmm)

# Developer tool: renders a .GEM metafile to a PNG with the same GDI player the worker uses.
add_executable(wst_gem_render gem_render_tool.cpp win_gem_player.cpp)
target_link_libraries(wst_gem_render PRIVATE wst_core gdi32 user32)

# Developer/user tool: lists the Windows MIDI devices and plays a test chord.
add_executable(wst_midi_probe midi_probe_tool.cpp win_midi.cpp)
target_link_libraries(wst_midi_probe PRIVATE wst_core winmm)
