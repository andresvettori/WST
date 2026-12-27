# WST

WST is a user-mode Atari ST/STE emulator project. The repository currently contains
the Hito 1 SDL worker skeleton and a first ARM64/MSVC integration of Moira.

## Documentation

- [Build and environment setup](docs/setup.md)
- [Moira ARM64/MSVC patch and submodule recovery](docs/moira-arm64.md)
- [ROM layout and profile selection](docs/roms.md)
- [Architecture notes](docs/architecture.md)
- [Implementation roadmap](docs/implementation-roadmap.md)
- [Capability survey (WST vs Hatari/ASE/esp32ste, goals and plan)](docs/capability-survey.md)
- [Third-party dependencies](third_party/README.md)

## Current status

- `worker`: SDL2 accelerated window and synthetic test framebuffer.
- `stexec`: minimal target resolver scaffold.
- Moira: builds as an ARM64 static library; not yet connected to the worker bus.
- EmuTOS: images are stored locally in `roms/`; ROM files are not committed.

## License

WST is licensed under the MIT License. See [LICENSE](LICENSE). Third-party
dependencies and references with separate licenses are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Quick start (Windows ARM64)

Open a terminal and load the ARM64 Visual Studio environment:

```cmd
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsarm64.bat"
```

From the repository root:

```powershell
cmake --preset windows-msvc-debug
cmake --build build/windows-msvc-debug --parallel
```

The presets currently target ARM64 and require the Visual Studio 2022 BuildTools
paths recorded in [CMakePresets.json](CMakePresets.json). See
[docs/setup.md](docs/setup.md) for installation, path adjustment and troubleshooting.

## Verify ARM64 binaries

From the ARM64 environment:

```cmd
dumpbin /headers build\windows-msvc-debug\src\worker\worker.exe | findstr /i "machine"
dumpbin /headers build\windows-msvc-debug\src\stexec\stexec.exe | findstr /i "machine"
```

The expected result for both executables is `AA64 machine (ARM64)`.
