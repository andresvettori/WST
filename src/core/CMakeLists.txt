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

if(BUILD_TESTING)
    add_executable(wst_phase_b_tests
        phase_b_tests.cpp
    )
    target_link_libraries(wst_phase_b_tests PRIVATE wst_core)
    add_test(
        NAME wst_phase_b
        COMMAND wst_phase_b_tests
        "${CMAKE_SOURCE_DIR}/roms/emutos-192k-1.4/etos192uk.img"
    )

    add_executable(wst_phase_a_tests
        phase_a_tests.cpp
    )
    target_link_libraries(wst_phase_a_tests PRIVATE wst_core)

    add_test(
        NAME wst_phase_a
        COMMAND wst_phase_a_tests
        "${CMAKE_SOURCE_DIR}/roms/emutos-192k-1.4/etos192uk.img"
        "${CMAKE_SOURCE_DIR}/roms/emutos-256k-1.4/etos256uk.img"
    )
endif()
