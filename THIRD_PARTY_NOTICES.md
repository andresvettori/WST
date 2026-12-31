# Third-party notices

## esp32ste

Selected Atari ST/STE implementation concepts are informed by
`rlucencic/esp32ste`, licensed under the MIT License:

https://github.com/rlucencic/esp32ste

Copyright (c) 2026 Robert Lucencic

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## Clock Signal / CLK

https://github.com/TomHarte/CLK

The MIT license for Clock Signal is Copyright (c) 2015 Thomas Harte. WST may
use it as a reference; copied/adapted material must retain the upstream notice.

## Moira

Moira is included as a submodule and is MIT licensed. The upstream WST fork and
ARM64 compatibility branch are documented in `docs/moira-arm64.md`.

## ASE

ASE is GPLv3 and is used only as an architecture/behavior reference unless
and until WST separately adopts compatible code through an explicit review.
GPLv3 ASE source is not incorporated into WST under the WST MIT license.

## Libraries fetched by vcpkg

- SDL2 (zlib license): window, video, audio and input.
- nlohmann/json (MIT) and cpp-httplib (MIT): configuration files and the loopback configuration UI.
- libslirp (BSD-3-Clause) and its dependencies glib (LGPL-2.1+), pcre2 (BSD), libiconv (LGPL), gettext/libintl (LGPL) and libffi (MIT): the user-mode NAT network backend. They are used as shared libraries (DLLs) built by vcpkg; replace them by rebuilding with vcpkg.

## References (no code copied)

Hatari (GPL) and ASE (GPLv3) were read for hardware behaviour and architecture only; their code is not part of WST. FreeMiNT (GPL) and ARAnyM sources were read for the NatFeats / `nfeth` protocol.

## Munt (libmt32emu)

The Roland MT-32 / CM-32L emulation (`midi.out = "mt32"`) uses libmt32emu from the Munt project, licensed under the
GNU Lesser General Public License v2.1 or later:

https://github.com/munt/munt (release `munt_2_8_4`, source in `third_party/munt/mt32emu`, unmodified)

Copyright (C) 2003-2026 Dean Beeler, Jerome Fisher, Sergey V. Mikayev and contributors.

WST builds it as a separate shared library (`mt32emu-2.dll`, loaded at run time only when the MT-32 output is selected), so it can be
replaced by a modified build of the same library. The license texts are in `third_party/munt/mt32emu/COPYING.LESSER.txt` and
`COPYING.txt`. The MT-32 ROM images are not included and must come from the user.
