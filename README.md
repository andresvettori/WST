# WST

**An Atari ST / STE / TT030 emulator that behaves like part of Windows.**

WST runs Atari programs the way Windows runs native ones: double-click a `.PRG`, `.TOS`, `.APP`, `.ST`, `.MSA` or `.STX` file in Explorer and it opens in its own window, one emulator instance per program. It can also boot a complete machine (TOS, EmuTOS, MagiC, FreeMiNT with XaAES) from hard-disk images, with a profile per setup, a tray icon, a browser-based configuration page and optional network access.

It is written in C++20 for Windows (ARM64 first), uses the [Moira](https://github.com/dirkwhoffmann/Moira) 68000-family core, SDL2 for video, audio and input, and libslirp for networking. It is MIT licensed.

> **Status:** working and actively developed. ST, STE and TT030 machines boot real TOS, MagiC and FreeMiNT systems; see [What works](#what-works) and [Known limits](#known-limits).

---

## Contents

- [Why WST](#why-wst)
- [What works](#what-works)
- [Known limits](#known-limits)
- [Quick start](#quick-start)
- [Building](#building)
- [Running](#running)
- [Profiles and configuration](#profiles-and-configuration)
- [Hard disks, overlays and host folders](#hard-disks-overlays-and-host-folders)
- [Networking](#networking)
- [Architecture](#architecture)
- [Testing and diagnostics](#testing-and-diagnostics)
- [Repository layout](#repository-layout)
- [Documentation](#documentation)
- [Legal](#legal)
- [License](#license)

---

## Why WST

Most emulators ask you to configure a machine and then work inside it. WST aims at the opposite for everyday use: an Atari program is just a file you open.

- **Explorer integration**: `.PRG`, `.TOS`, `.APP` and `.ST`/`.MSA` associations; each program gets its own window and its own emulator process. Opening a program that is already running focuses its window instead of starting a second copy.
- **Safe by default**: floppy and hard-disk images are opened in *overlay* mode, the original file is never modified and the changes are kept in a side file you can discard.
- **Profiles**: a profile is a folder with a `profile.json` plus whatever it needs (ROM, disk images). Switch between a games setup, a TOS 3.06 workstation, a MagiC setup or a FreeMiNT box.
- **Host folders as drives**: a Windows folder can be mounted as a GEMDOS drive, so you can run a program straight from a folder without making a disk image.
- **MIDI**: the ST/STE/TT MIDI port is connected to the Windows MIDI devices (default: the built-in GS synthesizer), in and out, with SysEx and running status.
- **Disk image editor**: the configuration page has a *Disk images* tab to create blank floppies (360 KB, 720 KB, 1.44 MB) and hard disks (4 to 2000 MB, Atari or DOS partition table), browse an image, and add, extract, rename or delete files and folders, without starting the emulator. It reads floppy images, DOS and Atari (AHDI) partitions and raw byte-swapped drive images.
- **Tray icon and web UI**: list running instances, pause, reset, focus or close them, and edit the configuration from a loopback-only web page.
- **Host folders in MiNT**: `storage.hostfs` shares Windows folders as `u:\<letter>` through the HOSTFS NatFeat, see [docs/config.md](docs/config.md#host-folders-as-freemint-drives-storagehostfs-natfeats-hostfs).
- **Paste**: F9 types the Windows clipboard text into the guest, see [docs/config.md](docs/config.md#paste-text-host-clipboard-to-the-guest). Pictures (`SCRAP.IMG`) are shared too, see the same page.
- **Drag and drop**: drop a `.st`/`.msa` on a running window to swap the floppy in A: (boot disks such as games ask whether to restart and boot from it; Ctrl restarts without asking), or drop any files or folders (up to about 700 KB) to hand them to the guest on a temporary 720K floppy in A:. See [docs/config.md](docs/config.md#drag-and-drop).

## What works

### Machines

| Model | CPU | Notes |
|---|---|---|
| Atari ST / Mega ST | 68000 (also 68010) | Cycle-exact timing for 68000/68010 |
| Atari STE | 68000 | Blitter, DMA sound with Microwire, STE palette and fine scrolling |
| Atari TT030 | 68030 with MMU (also 68020, 68EC030) | TT-RAM up to 1 GB, TT video modes, TT-MFP, SCU, SCC, NVRAM, 32 MHz |

CPU clock is configurable (8 to 128 MHz). The caches of the 68020/68030 are modelled for timing; the CPU runs with the 24-bit bus for ST/STE and the 32-bit bus when TT-RAM is fitted.

### Hardware modelled

- **Video**: ST and STE shifter (low, medium, high, STE scrolling), TT shifter (TT low 320x480, TT medium 640x480, TT high 1280x960), monochrome and colour monitor selection, overscan, per-line palette changes, GLUE timing with HBL/VBL and Timer B on display enable.
- **Sound**: YM2149 PSG, STE DMA sound (mono/stereo, 6.25 to 50 kHz, TT clock rates), Microwire volume/tone. Audio is paced by emulated time, so TT 60/71 Hz modes keep the right pitch.
- **Interrupts and timers**: complete MFP 68901 (timers A-D, GPIP, priorities), second MFP and SCU on the TT, ACIA with an IKBD (keyboard, mouse, joystick, clock) implementation.
- **Storage**: floppy controller (WD1772 + DMA) with `.ST`, `.MSA` and Pasti `.STX` images (the latter read-only); ACSI and IDE hard-disk buses with raw images (partitioned or not); GEMDOS host-folder bridge; NVRAM; real-time clock.
- **Serial**: Z8530 SCC register-level model (the TT's serial chip). There is no host serial backend yet.
- **Network**: NatFeats `ETHERNET` (the FreeMiNT `nfeth` driver) with a libslirp NAT backend. See [Networking](#networking).
- **Input**: keyboard, mouse (with optional capture), joystick and Jagpad/STE pad mapping from host controllers, double-click assist for TOS' tight double-click window.

### Software tested

- **EmuTOS 1.4** (192K ST, 256K STE, 512K TT) boots to the desktop.
- **Atari TOS** 1.x, 2.06 and 3.06 (bring your own ROM).
- **MagiC** (several images, including 68030 builds).
- **FreeMiNT 1.19 + XaAES** booting from an ACSI hard-disk image on the TT, including the TCP/IP stack with the `nfeth` driver; browsers (HighWire, NetSurf) and the WRP client *Archaic* were used through the emulated network.
- GFA Basic, MP3 players (software decoding, slow on a 32 MHz 030 as on the real machine), music disks, games and demos.

## Known limits

- **Falcon030 is out of scope** (no DSP, no Falcon video or audio codec). Programs that insist on a Falcon-only feature, such as mxPlay, will not run.
- The clock of the video, I/O and DMA stays on the ST's 8 MHz base; for 68020+ the CPU simply gets proportionally more cycles per line. Only the 68000/68010 are cycle-exact.
- No SCSI (NCR 5380) targets, no host serial backend, no VME. The 68881/68882 FPU is available (on by default for a TT, optional with a 68020/68030).
- `ping` to hosts outside the emulated network does not answer on Windows (libslirp needs administrator rights for ICMP). TCP and UDP, DNS included, work normally. IPv4 only, no port forwarding yet.
- The presets target **Windows ARM64** with Visual Studio 2022 Build Tools. An x64 build should work with edited presets but is not tested.
- No snapshots, no debugger UI (see [Testing and diagnostics](#testing-and-diagnostics) for the headless tools).

## Quick start

1. Build WST ([Building](#building)).
2. Put a TOS or EmuTOS ROM somewhere and create a profile, or just run with the defaults. A ROM is **not** included.
3. Run something:

```cmd
rem Boot a floppy image
build\windows-msvc-release\bin\worker.exe game.st

rem Run a program from its folder (the folder becomes drive C:)
build\windows-msvc-release\bin\worker.exe C:\atari\games\foo\FOO.PRG

rem Boot a profile (a folder under %APPDATA%\WST\profiles\MyProfile)
build\windows-msvc-release\bin\worker.exe --profile-name MyProfile

rem Explorer integration: pick the profile from a list
build\windows-msvc-release\bin\stexec.exe --profiles
```

## Building

Everything the build needs is in this repository or fetched by it (details and troubleshooting in [docs/setup.md](docs/setup.md)).

**Requirements**

- Windows 10/11 (ARM64 host recommended), Visual Studio 2022 Build Tools with the C++ ARM64 tools, Windows SDK, CMake and Ninja. The paths are recorded in [CMakePresets.json](CMakePresets.json); edit them if your install differs.
- Git with submodule support.
- Internet access on the first configure: vcpkg downloads SDL2, nlohmann-json, cpp-httplib and libslirp (which pulls glib, pcre2, gettext and others). **The first configure takes about an hour** when the vcpkg binary cache is empty (glib and gettext); later builds restore from the cache in seconds.

**Commands**

```cmd
git clone --recurse-submodules https://github.com/andresvettori/WST.git
cd WST
scripts\build-windows.cmd debug      rem configure and build everything (Debug)
scripts\build-windows.cmd release    rem worker, stexec, wst-tray, wst_frame_dump, wst_mkdisk
scripts\test-windows.cmd             rem build Debug and run all tests
```

The scripts load the Visual Studio environment themselves (override with the `VSDEVCMD` variable). The manual route is `cmake --preset windows-msvc-release` followed by `cmake --build build/windows-msvc-release`.

**Moira**: `third_party/moira` is a fork of Moira with an ARM64 fix and two small additions WST needs (cache timing-only mode and an MMU table-walk flag). If the fork's commit cannot be fetched, the same changes are kept as portable patches in `patches/`, see [docs/moira-arm64.md](docs/moira-arm64.md).

**Tests need two ROMs**: `roms/emutos-192k-1.4/etos192uk.img` and `roms/emutos-256k-1.4/etos256uk.img` (EmuTOS 1.4, free software from <https://emutos.sourceforge.io>). Without them ten of the sixteen tests fail on loading the ROM.

## Running

| Program | What it is |
|---|---|
| `worker.exe` | The emulator: one SDL window per machine. Takes a program, a floppy image, a ROM or a profile. |
| `stexec.exe` | Launcher for Explorer associations and "Open with"; one worker per program, focuses an existing window. With no arguments it shows the profile selector. |
| `wst-tray.exe` | Notification-area icon: lists running instances (focus, pause, reset, close), opens the configuration page, toggles start with Windows. |
| `wst_mkdisk.exe` | Builds a partitioned FAT16 hard-disk image from a host folder (`--ahdi` for an Atari partition table). |
| `wst_fatimg.exe` | Inspects and edits FAT12/16 disk images from the command line (new floppy or hard disk, list, get, put, mkdir, rm); the same engine as the *Disk images* page of the configuration UI. |
| `wst_midi_probe.exe` | Lists the Windows MIDI devices (names for `midi.out` / `midi.in`) and plays a test chord. |
| `wst_frame_dump.exe` | Headless runner that writes a PNG; used for tests and diagnostics. |

Useful worker options: `--model st|ste`, `--rom file`, `--cpu 68000|68010|68020|68030|68030mmu|68040`, `--mhz N`, `--acsi0..7 img`, `--ide0|--ide1 img`, `--hd-ro`, `--hd-direct`, `--profile-name N`, `--no-autorun`. Run `worker.exe --help` for the full list.

## Profiles and configuration

Configuration is layered JSON; each layer states only what it overrides:

`config.json` (global) < `kinds/<game|gem|tos>.json` < `programs/<name>-<hash>.json` < `--profile file` < command line.

It lives in `%APPDATA%\WST` (override with `WST_CONFIG_DIR` or `--config-dir`). A **profile folder** (`%APPDATA%\WST\profiles\<Name>\profile.json`) is self-contained: relative paths for the ROM, disk images and drive folders resolve against it, and hard-disk overlays are stored in its `overlays` folder.

A TT030 running FreeMiNT with networking looks like this:

```json
{
  "machine": { "model": "ste", "rom": "tos306uk.img", "ramKb": 4096,
               "cpu": "68030mmu", "cpuMHz": 32, "ttRamKb": 65536 },
  "storage": {
    "hardDisks": [ { "bus": "acsi", "unit": 0, "path": "card.img", "mode": "overlay" } ]
  },
  "video":   { "monitor": "mono" },
  "input":   { "joystick": false },
  "network": { "mode": "nfeth", "backend": "slirp", "hostAccess": false }
}
```

Profiles are created and edited from the tray: **Settings > Profiles** (new from a template, edit, duplicate, start, delete to the Recycle Bin) and started from **Start profile** in the tray menu.

Main options: `machine` (model, ROM, ST-RAM, CPU, clock, TT-RAM, CPU caches), `storage` (floppies, GEMDOS drives, hard disks), `video` (scale, fullscreen, monitor), `audio` (volume), `input` (mouse capture, joystick, double-click assist) and `network`. The complete reference is [docs/config.md](docs/config.md); example profiles are in [docs/profiles/](docs/profiles/).

## Hard disks, overlays and host folders

- **Overlay (default)**: the image is never written. Changed sectors go to `overlays/<name>.hdo` and are reloaded on the next run. Delete the file to discard the changes.
- **Direct**: writes go to the image itself. Use it only for images you can afford to change.
- **Read-only**: writes are rejected.
- **GEMDOS drives**: `storage.drives` maps Windows folders to drive letters C: to P:. Running a program whose folder is not under a drive mounts that folder automatically.
- **Make an image**: `wst_mkdisk <folder> out.img 32 --ahdi --label LABEL` builds a 32 MB FAT16 image from a folder.

Disk-driver software (such as HDDRIVER) and TOS/MagiC/FreeMiNT distributions are **not** included.

## Networking

WST emulates the **NatFeats `ETHERNET`** interface used by ARAnyM, which the FreeMiNT `nfeth` driver talks to. Behind it, a libslirp backend gives the guest an IPv4 NAT: the guest is `10.0.2.15`, the gateway `10.0.2.2` and the DNS server `10.0.2.3`.

```json
"network": { "mode": "nfeth", "backend": "slirp", "hostAccess": false }
```

- `mode`: `none` (default) or `nfeth`. With the mode off, the NatFeats opcodes stay illegal instructions, as on real hardware.
- `backend`: `slirp` (real NAT) or `loopback` (test backend that answers ARP and ping for the gateway only).
- `hostAccess`: when `true`, the guest can reach services on your PC at `10.0.2.2` (for example a local web proxy). Off by default.

Guest setup (FreeMiNT 1.19): use a kernel built with NatFeats support (`mint030h.prg` under the name `mint030.prg`), copy `nfeth.xif` to the system folder root and bring the interface up in `mint.cnf` (`ifconfig eth0 addr 10.0.2.15 netmask 255.255.255.0 up`, `route add default eth0 gw 10.0.2.2`). Step by step in [docs/config.md](docs/config.md).

Slow browsers on a 32 MHz 030 work well through a rendering proxy such as [WRP](https://github.com/tenox7/wrp) running on the host with `hostAccess` enabled (the native client Archaic defaults to `http://10.0.2.2:8080/`).

## Architecture

```
 Explorer ──► stexec ──► worker (one process per machine) ◄── wst-tray
  .PRG .ST      │            │  ▲                              │  ▲
                │            │  └── named-pipe control ────────┘  └── loopback web UI
                ▼            ▼                                         (token-protected)
          profile resolver   ┌────────────────────────────┐
          (layered JSON)     │ StMachine (src/core)       │
                             │  Moira 680x0 core          │
                             │  GLUE / MFP x2 / SCU       │
                             │  Shifter ST·STE·TT         │
                             │  YM2149, DMA sound         │
                             │  WD1772 + DMA, ACSI, IDE   │
                             │  IKBD, ACIA, SCC, NVRAM    │
                             │  Blitter, GEMDOS bridge    │
                             │  NatFeats ─► NetBackend ──►│─ libslirp (NAT)
                             └────────────────────────────┘
                                  SDL2: window, audio, input
```

- `src/core` is a static library with no UI. The bus, timing and devices live in `StMachine`; the worker only feeds it host events and presents its framebuffer and audio.
- Pacing follows **emulated time** (video frame duration), not a fixed 50 Hz, so TT modes at 60 or 71 Hz stay in tune.
- The core is covered by unit tests per hardware area (`wst_phase_*`) and can run headless with `wst_frame_dump`.

More: [docs/architecture.md](docs/architecture.md) and the per-change audit log [docs/phase-audits.md](docs/phase-audits.md).

## Testing and diagnostics

```cmd
scripts\test-windows.cmd
```

runs the 16 CTest suites (CPU timing, MFP/GLUE, DMA/FDC, blitter, video, DMA sound rates, hard disks, SCC, NatFeats and the slirp backend, IPC, launcher and tray). Real-network check for the NAT backend: set `WST_SLIRP_NET=1` and run `wst_phase_g_tests`.

`wst_frame_dump <rom> <frames> <out.png> <stRamKB>` runs a machine without a window and is controlled by environment variables, for example `WST_CPU`, `WST_MHZ`, `WST_TTRAM`, `WST_ACSI0=<image>`, `WST_HOSTDIR`, `WST_SCRIPT` (timed key/mouse events and screenshots), `WST_DASM`, `WST_ITRACE`, `WST_NFTRACE`, `WST_WAV`. The worker writes a `worker-crash.log` in the configuration folder if it dies from an unhandled exception.

## Repository layout

```
src/core      machine, devices, config, host disk and GEMDOS bridge, NatFeats, slirp backend, tests
src/worker    SDL emulator process
src/stexec    Explorer launcher and file associations
src/tray      tray icon and loopback web configuration UI
src/ipc       control pipes between processes
third_party   Moira (submodule, fork) and esp32ste (reference submodule)
patches       portable patches for the Moira fork
scripts       build and test scripts
docs          configuration, setup, architecture, audit log, ROM notes
roms          local ROMs (not versioned except the README)
```

## Documentation

- [Build and environment setup](docs/setup.md)
- [Configuration reference](docs/config.md) (profiles, CPU, TT-RAM, hard disks, network)
- [ROM layout and profile selection](docs/roms.md)
- [Architecture notes](docs/architecture.md)
- [Moira ARM64/MSVC patch and submodule recovery](docs/moira-arm64.md)
- [Change and verification log](docs/phase-audits.md)
- [Roadmap](docs/implementation-roadmap.md) and [capability survey against Hatari, ASE and esp32ste](docs/capability-survey.md)
- [Third-party dependencies](third_party/README.md)

## Legal

- WST does **not** include Atari ROMs, TOS, MagiC, FreeMiNT distributions, HDDRIVER or any commercial software. Use ROMs and software you are entitled to use. EmuTOS (GPL) is free to download.
- *Atari* and related names belong to their owners; this project is not affiliated with or endorsed by them.
- Hardware behaviour was studied from public documentation and from the open source emulators [Hatari](https://www.hatari-emu.org/) (GPL), ASE (GPLv3) and [esp32ste](https://github.com/rlucencic/esp32ste) (MIT). No code was copied from the GPL projects; esp32ste (MIT) and Moira (MIT) are used under their licenses. FreeMiNT and ARAnyM sources were read for the NatFeats protocol.

## License

WST is released under the MIT License, see [LICENSE](LICENSE). Third-party components and their licenses are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
