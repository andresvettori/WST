# Third-party dependencies

SDL2 is resolved via vcpkg.

Moira is included as a Git submodule at `third_party/moira` and is MIT licensed.

For ARM64/MSVC setup, submodule pinning and patch recovery, see:

- [docs/moira-arm64.md](../docs/moira-arm64.md)
- [patches/moira-arm64-msvc.patch](../patches/moira-arm64-msvc.patch)

The parent repository currently records a local Moira compatibility commit that
must be published to a fork/remotes or replaced by an upstream/patched pin before
normal clean clones can be guaranteed to resolve it.
