# Third-party dependencies

SDL2 is resolved via vcpkg.

Moira is included as a Git submodule at `third_party/moira` and is MIT licensed.

For ARM64/MSVC setup, submodule pinning and patch recovery, see:

- [docs/moira-arm64.md](../docs/moira-arm64.md)
- [patches/moira-arm64-msvc.patch](../patches/moira-arm64-msvc.patch)

Moira is configured to use the published fork at
https://github.com/andresvettori/Moira. The patch branch is
`arm64-msvc-move16`.

Munt (libmt32emu, LGPL 2.1+) is vendored unmodified in `third_party/munt/mt32emu` (release `munt_2_8_4`) and built as the shared
library `mt32emu-2.dll` (CMake `add_subdirectory`, C interface only). The worker loads it at run time when `midi.out` is `mt32`.
