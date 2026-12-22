add_library(wst_core STATIC
    st_machine.cpp
    atari_mfp.cpp
    atari_shifter.cpp
    atari_acia.cpp
    atari_dma_fdc.cpp
    atari_ste_audio.cpp
)

target_include_directories(wst_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(wst_core PUBLIC moira)

add_executable(wst_core_smoke
    core_smoke.cpp
)

target_link_libraries(wst_core_smoke PRIVATE wst_core)
