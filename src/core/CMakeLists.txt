add_library(wst_core STATIC
    st_machine.cpp
    atari_mfp.cpp
    atari_shifter.cpp
    atari_acia.cpp
    atari_scc.cpp
    natfeats.cpp
    hostfs.cpp
    gem_img.cpp
    fat_image.cpp
    stx_image.cpp
    zip_archive.cpp
    library.cpp
    scraper.cpp
    image_games.cpp
    gem_meta.cpp
    slirp_backend.cpp
    atari_ikbd.cpp
    atari_dma_fdc.cpp
    atari_ide.cpp
    atari_acsi.cpp
    hd_image.cpp
    atari_ste_audio.cpp
    atari_ym2149.cpp
    atari_blitter.cpp
    host_floppy.cpp
    host_disk.cpp
    config.cpp
    gemdos_bridge.cpp
)

target_include_directories(wst_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(wst_core PUBLIC moira nlohmann_json::nlohmann_json)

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

add_executable(wst_mkdisk mkdisk.cpp)
target_link_libraries(wst_mkdisk PRIVATE wst_core)
add_executable(wst_fatimg fatimg_tool.cpp)
target_link_libraries(wst_fatimg PRIVATE wst_core)
add_executable(wst_frame_dump frame_dump.cpp)
target_link_libraries(wst_frame_dump PRIVATE wst_core)

if(BUILD_TESTING)
    add_executable(wst_phase_d_tests phase_d_tests.cpp)
    target_link_libraries(wst_phase_d_tests PRIVATE wst_core)
    add_test(NAME wst_phase_d COMMAND wst_phase_d_tests
        "${CMAKE_SOURCE_DIR}/roms/emutos-192k-1.4/etos192uk.img")
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_c2_tests phase_c2_tests.cpp)
    target_link_libraries(wst_phase_c2_tests PRIVATE wst_core)
    add_test(NAME wst_phase_c2 COMMAND wst_phase_c2_tests
        "${CMAKE_SOURCE_DIR}/roms/emutos-192k-1.4/etos192uk.img")
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_f_tests phase_f_tests.cpp)
    target_link_libraries(wst_phase_f_tests PRIVATE wst_core)
    add_test(NAME wst_phase_f COMMAND wst_phase_f_tests)
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_g_tests phase_g_tests.cpp)
    target_link_libraries(wst_phase_g_tests PRIVATE wst_core)
    add_test(NAME wst_phase_g COMMAND wst_phase_g_tests
        "${CMAKE_SOURCE_DIR}/roms/emutos-256k-1.4/etos256uk.img")
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_i_tests phase_i_tests.cpp)
    target_link_libraries(wst_phase_i_tests PRIVATE wst_core)
    add_test(NAME wst_phase_i COMMAND wst_phase_i_tests
        "${CMAKE_SOURCE_DIR}/roms/emutos-192k-1.4/etos192uk.img")
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_j_tests phase_j_tests.cpp)
    target_link_libraries(wst_phase_j_tests PRIVATE wst_core)
    add_test(NAME wst_phase_j COMMAND wst_phase_j_tests)
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_n_tests phase_n_tests.cpp)
    target_link_libraries(wst_phase_n_tests PRIVATE wst_core)
    add_test(NAME wst_phase_n COMMAND wst_phase_n_tests
        "${CMAKE_SOURCE_DIR}/roms/emutos-192k-1.4/etos192uk.img")
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_o_tests phase_o_tests.cpp)
    target_link_libraries(wst_phase_o_tests PRIVATE wst_core)
    add_test(NAME wst_phase_o COMMAND wst_phase_o_tests)
    add_executable(wst_phase_p_tests phase_p_tests.cpp)
    target_link_libraries(wst_phase_p_tests PRIVATE wst_core)
    add_test(NAME wst_phase_p COMMAND wst_phase_p_tests "${CMAKE_SOURCE_DIR}/roms/emutos-256k-1.4/etos256uk.img")
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_q_tests phase_q_tests.cpp)
    target_link_libraries(wst_phase_q_tests PRIVATE wst_core)
    add_test(NAME wst_phase_q COMMAND wst_phase_q_tests "${CMAKE_SOURCE_DIR}/roms/emutos-256k-1.4/etos256uk.img")
endif()

if(BUILD_TESTING)
    add_executable(wst_phase_r_tests phase_r_tests.cpp)
    target_link_libraries(wst_phase_r_tests PRIVATE wst_core)
    add_test(NAME wst_phase_r COMMAND wst_phase_r_tests "${CMAKE_SOURCE_DIR}/roms/emutos-256k-1.4/etos256uk.img")
endif()

# Optional NAT networking (libslirp, from vcpkg): enables network.backend "slirp".
find_path(SLIRP_INCLUDE_DIR slirp/libslirp.h)
find_library(SLIRP_LIBRARY NAMES slirp)
if(SLIRP_INCLUDE_DIR AND SLIRP_LIBRARY AND WIN32)
    message(STATUS "libslirp found: ${SLIRP_LIBRARY}")
    target_include_directories(wst_core PRIVATE ${SLIRP_INCLUDE_DIR})
    target_compile_definitions(wst_core PUBLIC WST_HAVE_SLIRP=1)
    target_link_libraries(wst_core PUBLIC ${SLIRP_LIBRARY} ws2_32)
else()
    message(STATUS "libslirp not found: network.backend \"slirp\" unavailable")
endif()
