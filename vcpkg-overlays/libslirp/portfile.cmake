# Overlay of the vcpkg port: the stock port downloads a GitLab "archive" tarball whose bytes GitLab regenerates (its SHA-512 changed
# and broke the CI build). A git checkout of the very same commit (tag v4.9.0) is content-addressed, so it cannot drift.
vcpkg_from_git(
    OUT_SOURCE_PATH SOURCE_PATH
    URL https://gitlab.freedesktop.org/slirp/libslirp.git
    REF c32a8a1ccaae8490142e67e078336a95c5ffc956
)

if(VCPKG_HOST_IS_WINDOWS)
    vcpkg_acquire_msys(MSYS_ROOT)
    vcpkg_add_to_path("${MSYS_ROOT}/usr/bin")
endif()

vcpkg_configure_meson(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        ${OPTIONS}
)

vcpkg_install_meson(ADD_BIN_TO_PATH)

vcpkg_fixup_pkgconfig()

vcpkg_copy_pdbs()

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYRIGHT")
