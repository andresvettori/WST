add_executable(stexec
    main.cpp
)

target_compile_definitions(stexec PRIVATE SDL_MAIN_HANDLED)
