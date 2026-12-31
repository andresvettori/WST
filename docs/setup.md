# Configuracion y compilacion

Este documento describe el entorno usado para el primer esqueleto ARM64 de WST.
Las rutas de Visual Studio Build Tools estan fijadas actualmente en
`CMakePresets.json`; si la instalacion se encuentra en otro directorio o nivel de
parche, actualizar el preset.

## Requisitos

- Windows 10/11 en ARM64 o con herramientas ARM64 disponibles.
- Visual Studio 2022 Build Tools o IDE con:
  - Desktop development with C++.
  - MSVC x86/x64 and ARM64 build tools.
  - Windows SDK.
  - CMake tools for Windows.
  - Ninja.
- vcpkg integrado en Visual Studio o disponible localmente.
- Git con soporte de submodulos.

Rutas usadas por este repositorio en el entorno actual:

```text
Visual Studio: C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
ARM64 cl:      C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207\bin\Hostarm64\arm64\cl.exe
ARM64 link:    C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207\bin\Hostarm64\arm64\link.exe
CMake:         C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe
Ninja:         C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe
vcpkg:         C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\vcpkg
vcvarsarm64:   C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsarm64.bat
```

Las rutas pueden variar por edition, install location y patch de MSVC.

## Inicializar el repositorio

```powershell
cd C:\Projects\Me\WST
git submodule sync --recursive
git submodule update --init --recursive
```

El submodulo de Moira requiere atencion especial. El padre apunta actualmente a
`e6ef67fabfcde791f562936f723499a05797e844`, un commit creado localmente en el
submodulo y que todavia no se confirmo publicado en el remoto usado por el padre.
Consultar [moira-arm64.md](moira-arm64.md) antes de `submodule update` en una clonacion
nueva.

## Cargar el entorno ARM64

Usar `vcvarsarm64.bat` en `cmd.exe`; no basta con abrir el shell actual de PowerShell
si no contiene las variables y rutas generadas por el script:

```cmd
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsarm64.bat"
where cl
where cmake
where ninja
where vcpkg
```

Se debe verificar que `cl` y `link` sean `Hostarm64\arm64`, no `Hostx64\x64`.

## Configurar CMake

Desde el entorno ARM64:

```cmd
cd /d C:\Projects\Me\WST
"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --preset windows-msvc-debug
```

Para Release:

```cmd
cmake --preset windows-msvc-release
```

El preset usa:

- `generator: Ninja`.
- target triplet vcpkg `arm64-windows`.
- toolchain de la instalacion Visual Studio indicada.
- compilador/linker ARM64 explicitados.
- build directory `build/windows-msvc-debug` o
  `build/windows-msvc-release`.

La primera configuracion puede descargar/compilar SDL2 y tardar varios minutos.
Los paquetes quedan registrados en el directorio de build.

## Compilar

```cmd
cd /d C:\Projects\Me\WST
cmake --build build\windows-msvc-debug --parallel
```

Targets principales:

```cmd
cmake --build build\windows-msvc-debug --target moira --parallel
cmake --build build\windows-msvc-debug --target worker --parallel
cmake --build build\windows-msvc-debug --target stexec --parallel
```

Salida actual:

```text
build\windows-msvc-debug\src\worker\worker.exe
build\windows-msvc-debug\src\stexec\stexec.exe
build\windows-msvc-debug\moira-build\moira.lib
```

## Verificar arquitectura

```cmd
dumpbin /headers build\windows-msvc-debug\src\worker\worker.exe | findstr /i "machine"
dumpbin /headers build\windows-msvc-debug\src\stexec\stexec.exe | findstr /i "machine"
dumpbin /headers build\windows-msvc-debug\moira-build\moira.lib | findstr /i "machine"
```

Los ejecutables deben informar `AA64 machine (ARM64)`.

## vcpkg y baseline

`vcpkg.json` declara SDL2 y un `builtin-baseline` de vcpkg:

```text
3af1d1e60af2b2abf55760538cd607829029b07a
```

Este baseline fue seleccionado por el snapshot instalado. Si se cambia o actualiza
vcpkg, resolver la baseline compatible antes de asumir reproducibilidad.

Para inspeccionar SDL2:

```cmd
vcpkg list
vcpkg version
```

## Ajustar herramientas de otra instalacion

Si Visual Studio/MSVC esta en otra ubicacion:

1. Buscar `vcvarsarm64.bat`, CMake, Ninja y vcpkg.
2. Cambiar las cuatro rutas relevantes en `CMakePresets.json`:
   - `CMAKE_TOOLCHAIN_FILE`.
   - `CMAKE_MAKE_PROGRAM`.
   - `CMAKE_CXX_COMPILER`.
   - `CMAKE_LINKER`.
3. Eliminar el build dir y reconfigurar para evitar cacheado de un toolchain anterior.
4. Verificar que el triplet permanezca `arm64-windows`.

Ejemplo de limpieza:

```cmd
cmake -E remove_directory build\windows-msvc-debug
cmake --preset windows-msvc-debug
```

## Problemas comunes

### CMake genera /machine:x64

Causas tipicas:

- `vcvarsarm64.bat` no fue cargado.
- CMake conserva un `CMAKE_CXX_COMPILER`/`CMAKE_LINKER` x64 en el cache.
- El preset no se usa o hay otro build directory.

Verificar `CMakeCache.txt` y eliminar el build dir.

### Library machine type ARM64 conflicts con target machine type x64

No mezclar SDL2 ARM64 con un linker/compilador x64 ni Windows SDK libs x64.
El target triplet y el entorno deben ser ARM64 de punta a punta.

### vcpkg exige builtin-baseline

Agregar o actualizar `builtin-baseline` en `vcpkg.json` con un baseline valido para
la instalacion de vcpkg usada.

### Ninja no encontrado

Verificar `CMAKE_MAKE_PROGRAM` y, si Ninja no existe en esa ruta, buscarlo en la
instalacion de Visual Studio o agregar su directorio al entorno.

## Building from a fresh clone (checklist)

Everything the build needs is in the repository or is fetched by it:

- **Sources**: this repo plus the `third_party/moira` submodule (the Moira fork, branch `wst-timing-cache-mmu`). `third_party/esp32ste` is a reference only and is not needed to build.
- **Moira changes WST depends on**: `Cache::timingOnly` and `MMU030::walking` (and the ARM64 `move16Block` rename). They are in the fork commit that the submodule pointer records. If that commit cannot be fetched, apply `patches/moira-arm64-msvc.patch` and then `patches/moira-wst-cache-mmu.patch` on top of upstream Moira `990e3d5` (see [moira-arm64.md](moira-arm64.md)).
- **Libraries**: SDL2, nlohmann-json, cpp-httplib and libslirp come from vcpkg through `vcpkg.json` (pinned baseline). libslirp pulls glib, pcre2, gettext and others and needs meson and msys2, which vcpkg downloads itself. The first configure on a machine with no vcpkg binary cache takes about an hour (glib/gettext); later ones restore from the cache in seconds. The runtime DLLs (`slirp-0.dll`, `glib-2.0-0.dll`, ...) are copied next to the executables by vcpkg.
- **Tools**: Visual Studio 2022 Build Tools with the ARM64 C++ tools, Windows SDK, CMake and Ninja (the paths in `CMakePresets.json` must match the install), Git.
- **Not in the repo (copyright)**: TOS ROMs, MagiC, FreeMiNT distributions, disk images. See [roms.md](roms.md) and [config.md](config.md). The unit tests need two EmuTOS 1.4 images (free software, GPL): `roms/emutos-192k-1.4/etos192uk.img` and `roms/emutos-256k-1.4/etos256uk.img`; download the 192K and 256K packages from https://emutos.sourceforge.io and unpack them under `roms/`. Without them ten of the sixteen tests fail on `loadRom`.

Commands (from a normal `cmd` or PowerShell, no need to load the Visual Studio environment first):

```cmd
git clone --recurse-submodules <repo-url> WST
cd WST
scripts\build-windows.cmd debug          rem configure + build everything (Debug)
scripts\test-windows.cmd                 rem build Debug and run ctest (16 tests)
scripts\build-windows.cmd release        rem worker, stexec, wst_frame_dump, wst_mkdisk, wst-tray
```

`VSDEVCMD` may point to another `VsDevCmd.bat` if Visual Studio is installed elsewhere. If the MSVC version or install folder differs from `CMakePresets.json`, edit the preset (compiler, linker, ninja, vcpkg toolchain paths).

## Installer and releases (GitHub Actions)

The Windows ARM64 installer is built by the pipeline in `.github/workflows/build.yml`, not by hand:

- Every push to `main` and every pull request is built (preset `ci-release`, vcpkg pinned to the manifest baseline) and tested (`ctest`, with the EmuTOS 1.4 images downloaded and checked by SHA-256), then packaged. The run's **Artifacts** hold `WST-<version>-arm64-setup.exe`, `WST-<version>-arm64-portable.zip` and `SHA256SUMS.txt`.
- Pushing a tag `vX.Y.Z` also creates a GitHub Release with those files and generated notes (`git tag v0.1.0 && git push origin v0.1.0`).
- The job needs a native Windows ARM64 runner (`windows-11-arm`, free for public repositories).

What the installer does (`installer/wst.iss`, Inno Setup): per-user install under `%LOCALAPPDATA%\Programs\WST` (no administrator rights), Start-menu entries, optional file associations for `.PRG .TOS .TTP .APP .ST .MSA` (through `stexec --register`, as "Open with" or as the default), optional start of the tray icon at sign-in, the Visual C++ runtime next to the programs (nothing else to install) and the EmuTOS 1.4 images under `roms\`, where the programs look for them. Uninstalling removes the associations and asks whether to delete `%APPDATA%\WST` (settings, profiles, overlays); the default is to keep it. Upgrading is installing the new version over the old one (close the tray icon and the emulator windows first; Windows offers to do it).

To package a local release build without Inno Setup: `pwsh scripts\package-windows.ps1 -BuildDir build\windows-msvc-release -NoInstaller` makes the staged folder and the portable ZIP in `dist\`. The ZIP is unpacked anywhere and runs from there; `stexec.exe --register` adds the file associations by hand.

`stexec --register` and `--unregister` take `--quiet` (no message boxes; the installer uses it).
