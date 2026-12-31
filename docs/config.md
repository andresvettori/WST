# WST configuration

Profiles are JSON, layered; each layer only states what it overrides:

`config.json` (global) < `kinds/<game|gem|tos>.json` < `programs/<name>-<hash>.json` < `--profile file` < command line.

Directory: `%APPDATA%\WST` (override with `WST_CONFIG_DIR` or `--config-dir`). Writes are atomic (tmp + rename) so the future tray app and running workers can share it.

```json
{
  "machine": { "model": "ste", "rom": "C:/roms/tos.img", "ramKb": 1024 },
  "storage": {
    "floppyA": { "path": "game.msa", "mode": "overlay" },
    "drives":  [ { "letter": "C", "path": "D:/atari/c", "mode": "overlay" } ]
  },
  "video": { "scale": 3, "fullscreen": false },
  "audio": { "volume": 100 },
  "input": { "captureMouse": false }
}
```

- Floppy `mode`: `direct` (write back to the image; `.msa` is repacked), `overlay` (default: original untouched, changes kept in `overlays/<key>.st` and reloaded next run), `readonly` (WP error on write). Pasti `.stx` images are always read-only (writes report write protect; no overlay is created).
- `drives` maps host folders to GEMDOS drives C:..P: (letters A:/B: are floppies). Launching a program whose folder is not under a drive adds that folder as an extra drive (C: if none).
- `model` is informational for now (ROM size decides ST/STE).
- Worker: a `.st`/`.msa` positional argument boots that image in A:.

## Drive write mode

Each entry of `storage.drives` has `mode`: `direct` (writes go to the folder), `overlay` (the folder is never modified; changes, copies and deletions are kept in `overlays/<key>-<letter>` under the config dir) or `readonly`. The legacy `"readOnly": true` is still read (as `readonly`) and is dropped when the profile is saved. The folder of a launched program that is not under any configured drive becomes drive C: automatically, always in `overlay` mode.

## Mouse

`machine.model`: `st` (default, EmuTOS 192K) or `ste` (EmuTOS 256K: blitter, DMA sound, Microwire, STE palette). `--model` on the worker command line does the same. An explicit `machine.rom` decides by its size (256K or more = STE). The reference emulator (esp32ste) takes the model explicitly and enables the blitter only on non-ST models, which is what the ROM size gives us here.

`input.joystick`: `true` starts with the keyboard joystick on (arrows + Ctrl/Space as port-1 joystick; F8 toggles at runtime; while on, those keys do not reach the ST as keys).

`input.captureMouse`: `false` (default) is the integrated pointer (the host cursor drives the Atari pointer, F12 captures); `true` starts captured in relative mode (F12 releases).

## Discarding overlay changes

The web UI shows "Discard changes" on every `overlay` drive (and "Discard changes to the program folder" in the Program scope). It calls `GET /api/overlay?path=&letter=` (file count and size) and `POST /api/overlay/discard?path=&letter=`, which deletes `overlays/<key>-<letter>`. It is refused with 409 while any emulator instance is running, and it never touches the original folder.

## Folder layer

Besides global < kind < program there is a **folder** layer: `folders/<programKey(dir)>.json`. For a program, every ancestor folder's file is applied from the outermost to the nearest, after the kind layer and before the program layer. So a profile on `D:\Atari\GAMES` affects all games under it and one on `D:\Atari\GAMES\DKJUNIOR` overrides it for that game. Web UI: "A folder…".

## Disk access mode

`storage.gemdos`: **simple** (default when no `drives` are configured) packs the launched program's folder into a 720K floppy in A: (changes are kept in `overlays/<key>-pack.st`, the folder is never touched; "Delete cached changes" in the UI resets it) and boots the program from it. If the folder does not fit, WST falls back to GEMDOS automatically. **`true`** uses the GEMDOS bridge: host folders as drives C:..P:, any size, overlay/direct/readonly per drive. Configuring `drives` implies GEMDOS unless `gemdos` is `false`.

## Folder changed since the cache was made

In simple mode WST remembers a fingerprint of the folder (`overlays/<key>-pack.meta`: relative paths, sizes and modification times). If it differs at launch, `storage.onFolderChange` decides: `update` (default; the cached changes are discarded and the disk is rebuilt from the folder), `ask` (dialog: update or keep) or `ignore` (keep the cached changes). Without a previous fingerprint the cache is kept.

## Autorun of floppy images

`storage.autorunFloppies` (default `true`): a `.st`/`.msa` image boots at once. With `false`, or when Shift is held while opening the image in Explorer (`stexec` passes `--no-autorun`), the EmuTOS desktop starts first and the image is inserted in A: once it is up (about 10 s), so you can browse it or run a program from it. Floppy images also start with the keyboard joystick on unless `input.joystick` says otherwise (many games are joystick-only).
A floppy image (.st/.msa) boots on a clean machine: the GEMDOS bridge (drive C: etc.) is not installed for it unless `storage.gemdos` is `true`. With the bridge present, boot sectors/AUTO programs did not run (desktop instead).

## Drag and drop

Drop files on the emulator window: a single `.st`/`.msa` replaces the disk in floppy A: (mode from `storage.floppyA.mode`; overlay if the profile sets none, so the original is never modified). Anything else (files, folders, several items) is packed into a 720K FAT12 floppy kept in memory and inserted in A: (8.3 names; refused above about 700 KB). The old disk is ejected first and the new one goes in about 0.8 s later so TOS notices the change; the result is shown for a few seconds in the window title. Dropping a floppy image that is a **boot disk** (executable boot sector, or an `AUTO` folder in the root) asks (Windows dialog) **Yes = restart and boot from it / No = insert in A: only / Cancel**; any other image is just inserted in A: without asking. With **Ctrl held while dropping** it restarts at once without asking, so a game or demo boots from it (a boot disk is not readable as a data disk from a running desktop: EmuTOS says "may be damaged"). The transfer floppy is not written back.

## IKBD joystick wiring

As on the real IKBD (and Hatari's): while the mouse is on (the default), joystick 0 is not connected and joystick 1's fire button is reported as the **right mouse button** (packet `0xF9`), not in the joystick packet. Games that wait for "fire" through their own IKBD handler (1943) depend on this. The keyboard joystick and gamepad drive joystick 1.

## Jagpad / STE pads on the host

With `machine.model: "ste"`: gamepad 1 is pad A and gamepad 2 (if connected, hot-plug) is pad B; both: D-pad/left stick = directions, A/B/X = A/B/C, Y or Back = Option, Start = Pause, shoulders = `*` and `#`. With the keyboard joystick on (F8), the digit row or numpad gives the keypad `0`-`9`, `-` or numpad `*` = `*`, `=` or numpad `/` = `#` (pad A). Paddles are digital (centre/extremes).

## Hard-disk images (`storage.hardDisks`)

Raw disk images on the ACSI bus (units 0-7) or the IDE port (units 0-1, Falcon-layout registers at `$F00000`, usable on any model; HDDRIVER and EmuTOS find it). A layer replaces the whole list. `mode`: **`overlay` (default)** keeps the image untouched and stores written sectors in `<config>/overlays/<key>-<bus><unit>.hdo` (copy-on-write, persistent between runs; delete the file to start from the original), `readonly`, or `direct` (writes the image itself). CLI: `--acsi0..7 <img>`, `--ide0/--ide1 <img>` replace the profile list and use overlay unless `--hd-ro` / `--hd-direct`.

```json
{
  "machine": { "model": "ste", "rom": "C:\\ROMS\\tos162uk.rom", "ramKb": 4096 },
  "storage": { "hardDisks": [ { "bus": "acsi", "unit": 0, "path": "D:\\Atari\\JUAU2.img" } ] }
}
```

Suggested profiles (pass with `--profile`): *Games* = TOS 1.62 + the PPERA image on ACSI 0 (TOS 2.x is not game-compatible); *Work* = TOS 2.06 / iTOS 2.16, or EmuTOS + `AUTO\ETOS_FIX.PRG` + HDDRIVER, with the working disk on IDE 0.

## Profile folders and the selector

Each machine setup lives in its own folder: `%APPDATA%\WST\profiles\<Name>\profile.json` (or `$WST_CONFIG_DIR\profiles`).
Relative paths in `machine.rom`, `storage.floppyA/B`, `storage.drives[].path` and `storage.hardDisks[].path` resolve against that
folder, so a profile can be a self-contained directory (ROM copy, GEMDOS drive folders, disk images). Hard-disk overlay side files go
to `<profile folder>\overlays`.

- The settings page of the tray has a **Profiles** tab to create (from a template), edit, duplicate, start and delete profiles; delete goes to the Recycle Bin. Renaming a profile is not offered (overlay names depend on the image path): duplicate and delete instead.
- The tray icon has a **Start profile** submenu with the same folders; a running profile is ticked and starting it again raises its window (one instance per profile, so two machines never share a disk image).
- `worker --profile-name Games` loads the folder (merged after `--profile`, before command-line flags).
- `stexec` with no arguments, with `--profiles`, or opened on an `ATARI.PRG` / `DESKTOP.PRG` stub of at most 64 bytes shows a native
  Windows list of the profiles and starts the worker with `--profile-name <choice>` and no program.
  What then boots (AUTO folder, XBOOT, MiNT, NVDI, ...) is decided by the profile's own disk.

## CPU model and clock

`machine.cpu`: `"68000"` (default), `"68010"`, `"68020"`, `"68030"` (EC030, no MMU), `"68030mmu"` (full 68030 with PMMU), `"68040"`; `machine.cpuMHz`: 8 (default) to 128. CLI: `--cpu`, `--mhz`.
Moira models used: 68000, 68010, 68EC020, 68EC030, 68EC040 (the MMU is only exposed through `68030mmu`; the address bus stays 24-bit). Only 68000/68010 are cycle-exact.
The clock is an approximation: video, MFP, DMA, IKBD and sound stay on the 8 MHz clock and the CPU simply gets `cpuMHz/8` times more
cycles per line (about what a Mega STE does at 16 MHz, but with no cache model). Status with EmuTOS 1.4 256K: 68000/68010/68020 reach the desktop at 8..32 MHz;
**68030/68040 start but the screen stays black (not investigated yet)**.

## Monitor (`video.monitor`)
`"color"` (default) or `"mono"`. Selects the monitor-detect pin the OS reads (GPIP7; on the STE it is XORed with "DMA sound playing"). With `"mono"` TOS/EmuTOS/MagiC boot in ST high (640x400, black and white; pixel XOR palette-0 bit 0). With `"color"` the OS chooses low or medium itself (MagiC with the PPERA image: medium 640x200), so the resolution is a property of the OS setup, not of the profile. Example profiles: `MagiC` (`color`), `MagiC-Mono` (`mono`).

## TT-RAM (`machine.ttRamKb`)
FastRAM at `$01000000`, 0..1048576 KB. It needs `machine.cpu` 68020 or later: with a 68000/68010 the ST 24-bit address decoding stays (the option is ignored with a message). With a 32-bit CPU and TT-RAM fitted the bus decodes 32 bits, and `$FFFFxxxx` still maps to the I/O page. No TT TOS variables are set by the emulator: a ROM that probes for FastRAM (MagiC's does, in 128 KB steps) finds it and sets `$5A4`/`$5A8` itself. TT-RAM is not reachable by the ST DMA (ACSI/FDC), as on real hardware. Test with `WST_TTRAM=<KB>` in `wst_frame_dump`.

`machine.fpu`: `"none"`, `"68881"` or `"68882"` (a boolean works too: `true` = 68882). The floating-point coprocessor of a `68020`, `68030` or `68030mmu` machine. A TT ROM (TOS 3.xx) gets a 68882 by default, every other machine none, as on the real hardware (the ST and STE have no FPU slot; accelerator boards add one). The coprocessor needs a 68020 or later: with `68000`/`68010`/`68040` the key is ignored with a message (the `68040` model used here is the EC040, which has no FPU). Without a coprocessor, floating-point opcodes raise the line-F exception, so programs that probe for one (EmuTOS `_FPU` cookie, MiNT) see none. The arithmetic is Moira's own 80-bit implementation, so results are bit-identical on every host; FPU instructions are not cycle-exact.

`machine.cpuCaches` (bool, default true): emulate the 68020/68030 instruction and data caches. Set it to `false` for ST software that is not cache-aware: on the TT (TOS 3.06 + 68030 at 24/32 MHz) the PPERA/MagiC hard-disk loader of `mag62wd.img` ran stale cached code after clearing its BSS and crashed with illegal-instruction bombs; with the caches off it boots (timing differs only in cache hit discounts).

`input.doubleClickAssist` (bool, default true): TOS accepts a double click only within about 200 ms press to press (the AES default speed; measured: a release-to-press gap of 6 frames at 50 Hz works, 7 fails, on TOS 2.06 and 3.06), tighter than most hosts' double-click time. When SDL reports a double click and the first press is older than 150 ms, the worker injects a fast press+release before the real press, so TOS sees press, release, press (the first, slow click has already selected the icon).

## Network (`network.mode`, `network.backend`)

`network.mode`: `none` (default) or `nfeth`. `nfeth` turns on **NatFeats** (the illegal opcodes `$7300` / `$7301` that FreeMiNT and ARAnyM use to talk to the emulator) with an `ETHERNET` feature: the FreeMiNT `nfeth.xif` driver finds one interface, `eth0`, MAC `00:41:45:54:48:30`, interrupt level 3, API version 5. With the mode off, those opcodes stay illegal instructions as on a real machine.

`network.backend`: what is behind the interface. `loopback` is a test backend with no real network: it answers ARP requests and ICMP echo (ping) for `10.0.2.2` and `10.0.2.3`, so the guest side can be checked end to end.

`slirp` is a real user-mode NAT built on libslirp (what QEMU uses): the guest is `10.0.2.15`, gateway `10.0.2.2`, DNS server `10.0.2.3` (libslirp forwards the queries to the host's resolver), outgoing TCP, UDP and ICMP echo go out through ordinary host sockets, no driver or administrator rights needed. The guest cannot reach services bound to the host's `127.0.0.1` unless `network.hostAccess` is `true`. IPv4 only, no port forwarding yet. **`ping` to hosts outside 10.0.2.0/24 gets no answer on Windows** (libslirp needs a raw ICMP socket, i.e. administrator rights, and otherwise falls back to a UDP echo that nobody answers; QEMU has the same limit): `ping 10.0.2.2` works, and TCP and UDP (DNS, web, ...) work normally. Needs a build with libslirp (it is in `vcpkg.json`); otherwise the worker reports that the backend is not available.

`network.hostAccess` (`true` / `false`, default `false`, slirp only): lets the guest reach services listening on the host through `10.0.2.2` (that address is the host's `127.0.0.1`). Use it for a host-side helper, for example a web rendering proxy such as WRP started with `-l 127.0.0.1:8080` and opened in the guest browser as `http://10.0.2.2:8080`. Leave it off if you do not need it.

Guest side (verified on the TT with the `card.img` FreeMiNT 1.19):
- The stock `mint030.prg` is built **without** NatFeats, so `nfeth.xif` says "NatFeat not found". Use the `mint030h.prg` kernel (the Hades 030 build, which has them) under the name `mint030.prg`. It is built without the FAT driver of the normal kernel (`OLDTOSFS`: it uses the TOS file system through the HDD driver), so the VFAT / write-back cache options of `mint.cnf` have no effect.
- Copy `nfeth.xif` from `mint\1-19-cur\aranym\` to `mint\1-19-cur\` (the TCP/IP stack loads the `.xif` files of that folder at start; the `aranym` subfolder is only used when the emulator calls itself "ARAnyM").
- In `mint.cnf` bring the interface up: `exec u:/sbin/ifconfig eth0 addr 10.0.2.15 netmask 255.255.255.0 up` and `exec u:/sbin/route add default eth0 gw 10.0.2.2`.
- Diagnostics: `WST_NFTRACE=1` prints every NatFeats call and every transmitted frame; `WST_NFNAME=<text>` changes the name `NF_NAME` returns; `wst_frame_dump` enables NatFeats with `WST_NATFEATS=1`.

## Paste text (host clipboard to the guest)

**F9** in the emulator window types the Windows clipboard text into the guest as keystrokes (one key event every 2 VBLs by default (`WST_PASTE_GAP` changes it), about 12 characters a second; at most 20000 characters). It works in any program that takes keyboard input (GEM text fields, editors, shells, terminals) with no help from the guest. Keys held for the shortcut (Ctrl, Shift, Alt) are released first. The worker finds the keyboard tables of the guest ROM (TOS/EmuTOS, any country: UK, US, DE...) and types each character with the key and Shift state that produce it in that table; a ROM without such tables falls back to a US layout. Limits: a keyboard table loaded later by the guest OS (a MiNT/MagiC keymap) is not seen; characters with no key (accents, non-ASCII) are skipped and counted in the title notice. Copying from the guest to Windows is not available yet: it needs the guest's GEM clipboard (`SCRAP.TXT`) or a guest-side helper.

## GEM clipboard shared with Windows (`clipboard.sync`, experimental)

`clipboard.sync` (profile, default `false`): the GEM clipboard (`scrp_read` / `scrp_write` / `scrp_clear`, the `SCRAP.*` files) is shared with the Windows clipboard, with no folder to mount. The worker answers the three AES scrap calls itself: the guest is always told its scrap folder is `<hidden drive>:\CLIPBRD\` (the highest free letter, not shown on the desktop), which is a private temporary folder of the worker (`%TEMP%\wst-clip-<pid>`, removed on exit). It needs the GEMDOS bridge cartridge, which is added even when the profile has no host drives, so it is off by default and ignored for floppy-image programs (games).

- Windows to Atari: when the clipboard text changes, `SCRAP.TXT` is written (UTF-8 to the Atari ST character set, LF to CR LF, written aside and renamed) and every other `SCRAP.*` is removed so a stale image or metafile cannot win.
- Atari to Windows: when a program writes `SCRAP.TXT`, it is converted back and put on the Windows clipboard (the title shows "Copied N characters from the guest"). The files are checked about every half second.
- The Settings page has it under Machines > Profiles > Edit > Clipboard.
- Pictures (`SCRAP.IMG`, GEM Bit Image / XIMG): Windows to Atari, when the clipboard holds a picture and no text (it reads the registered format `PNG` first, flattening transparency onto white, then `CF_DIB`), the worker writes `SCRAP.IMG` in colour (XIMG with 1, 2, 4 or 8 planes: every colour of the picture when it has 256 or fewer, otherwise a 256-colour median-cut palette; no dithering, the guest AES reduces it if its screen needs it; a pure black and white picture is a plain IMG; larger than 1280x960 it is shrunk first; the title shows "Picture WxH sent to the guest"). Atari to Windows, when a program writes `SCRAP.IMG` (IMG or XIMG with 1 to 8 planes; XIMG palette, or black/white, or the 16 standard VDI pens) it is put on the Windows clipboard as `CF_DIB` (24 bit) plus `PNG`, together with the `SCRAP.TXT` text if the program wrote both. Drawings (`SCRAP.GEM`, a GEM VDI metafile): when a program writes a metafile that draws something itself (polylines, areas, markers, text, bars, circles, ellipses, arcs, pies, rounded rectangles, colours, line and fill styles, clipping; not the little wrapper GEM Paint writes around its IMG) the worker plays it through GDI and puts it on the Windows clipboard as a vector enhanced metafile (`CF_ENHMETAFILE`, so Word, Illustrator or Inkscape keep it as a drawing) plus a raster (`CF_DIB` and `PNG`); the title shows "Copied a drawing (N GEM records) from the guest". The `SCRAP.GEM` file is never changed, so pasting between Atari programs still works. Text is drawn with Arial (font ids 1 and 2) or Times New Roman, not with the guest fonts; fill patterns are approximated (dither styles as a flat tint, hatches as GDI hatches); raster operations (`vro_cpyfm`) and cell arrays are skipped. Windows to Atari there is no metafile conversion (a Windows picture goes as `SCRAP.IMG`). Not converted yet: `SCRAP.RTF`, 24-plane (true colour) images.
- Works with ROM TOS and EmuTOS (verified by the user with the QED editor in EmuTOS 1.4: text copied both ways). MagiC and FreeMiNT/XaAES have their own AES and are not verified; the hook goes over whatever trap #2 vector is current.

## FreeMiNT clipboard through NatFeats (`clipboard.nf`, experimental)

`clipboard.nf` (profile, default `false`): enables the NatFeats feature `CLIPBRD` (ARAnyM protocol version 1: `GET_VERSION`, `CLIP_OPEN`, `CLIP_CLOSE`, `CLIP_READ`, `CLIP_WRITE`). It shares the text clipboard with Windows for FreeMiNT, where `clipboard.sync` cannot work (MiNT replaces the GEMDOS vector and XaAES has its own AES). Text is converted between UTF-8 and the Atari ST charset; the guest sees LF line ends, as the ARAnyM driver expects.

Guest setup (the files come from the FreeMiNT snapshot `freemint-latest-aranym.zip`, folder `aranym/`; they are not part of a plain FreeMiNT install):
- copy `aranym.xfs` into the MiNT system folder (next to the other `.xfs`/`.xfx` modules) so it is loaded at boot; it provides `u:\host\clipbrd\scrap.txt`;
- in `xaaes.cnf` set `clipboard = u:\host\clipbrd\`;
- the kernel must be built with NatFeats: the stock `mint030.prg` is not (`aranym.xfs` is silently skipped and `u:\host` never appears). Use `mint030h.prg` under the name `mint030.prg` (see the network section above). Verified: with it `u:\host\clipbrd` exists and text copies both ways between QED and Windows.

Writes from the guest reach the Windows clipboard when the guest closes the file; reads fetch the Windows clipboard when the guest opens it. The window title shows "Copied N characters from the guest".

## FreeMiNT clipboard as a host folder (`clipboard.folder`, text and pictures)

`clipboard.nf` only carries text: `aranym.xfs` keeps every file of `u:\host\clipbrd\` except `scrap.txt` in guest RAM. `clipboard.folder` (profile, a drive letter, default none) is the alternative that also shares pictures: the worker creates a private temporary folder (`%TEMP%\wst-clip-<pid>`, removed on exit), offers it to FreeMiNT as a HOSTFS drive with that letter, and syncs `SCRAP.TXT` and `SCRAP.IMG` in it with the Windows clipboard exactly as `clipboard.sync` does (see above).

Setup: `hostfs.xfs` in the MiNT folder and a NatFeats kernel (see the HOSTFS section), then in `xaaes.cnf` (and the `SCRAPDIR` / `CLIPBRD` environment variables if you use them):

```
CLIPBOARD = u:\v\clipbrd\
```

for letter `V`. Do not load `aranym.xfs` for this (it would create its own `u:\host\clipbrd`). The letter must not be one of the `storage.hostfs` drives. Do not combine it with `clipboard.sync` (the GEMDOS bridge folder is skipped when this one is on). In the tray: Profiles, Clipboard group.

## Host folders as FreeMiNT drives (`storage.hostfs`, NatFeats HOSTFS)

`storage.hostfs` (profile, default none): a list of `{ "letter": "H", "path": "C:\\Users\\me\\Atari", "mode": "direct" | "readonly" }`. Each entry becomes `u:\h` (the letter, lower case) in FreeMiNT, with the folder's files and subfolders readable and writable from MiNT programs, long names included. It is the ARAnyM HOSTFS protocol (API version 4) answered by WST through the NatFeat `HOSTFS`, so it needs the FreeMiNT driver `hostfs.xfx` (see below) and a kernel with NatFeats (`mint030h.prg` under the name `mint030.prg`, as for `clipboard.nf`). In the tray, edit it under Profiles → "Host folders for FreeMiNT".

```json
"storage": { "hostfs": [ { "letter": "H", "path": "C:\\Users\\me\\Atari\\shared", "mode": "direct" } ] }
```

- The host folder is always taken from the profile, never from the guest: the guest only picks a letter that exists in the list.
- `readonly`: every write (create, delete, rename, attributes, times) is refused with a "write protected" error. `overlay` is not available for HOSTFS and is treated as `readonly`.
- Names: MiNT shows long names; in the TOS domain (a TOS program, or a drive MiNT mounts with TOS name rules) the names are shortened to 8+3 with a `~XX` hash and found again from that short name. Names with `\ / : * ? " < > |`, trailing dots or spaces and the Windows device names (`CON`, `NUL`, ...) are refused.
- Files are marked executable when their extension is `.prg .app .tos .ttp .gtp .acc .sh`. Owner and group are 0, permissions follow the host read-only attribute. There are no symbolic or hard links.
- Guest setup: copy `hostfs.xfx` (from the FreeMiNT snapshot `freemint-latest-aranym.zip`, folder `aranym/`; version 0.04) into the MiNT system folder **renamed to `hostfs.xfs`** (the kernel only loads `.xfs`, `.xdd`, `.xif`, `.km`; a trailing `x` means disabled), with the NatFeats kernel; MiNT then offers the drive as `u:\h`.
- Diagnostics: `WST_HOSTFS_TRACE=1` prints every HOSTFS sub-function and its result.

## Disk image editor (configuration page, "Disk images")

The tray's configuration page has a **Disk images** tab to prepare and inspect images without starting an emulator. The same engine is available on the command line as `wst_fatimg`.

- **New floppy** (360 KB single-sided, 720 KB double-sided, 1.44 MB) and **new hard disk** (4 to 2000 MB, one FAT16 partition) with an optional volume label. A hard disk gets either an **Atari (AHDI)** root sector (TOS, MagiC, HDDRIVER) or a **DOS (MBR)** partition table (EmuTOS, FreeMiNT, PC tools). A new image is formatted and empty; the file is created through a Save dialog and may replace an existing one only after Windows' own overwrite prompt.
- **Open** shows the partitions found (floppy boot sector, DOS primary and extended partitions, Atari GEM/BGM partitions including XGM chains) and lets you browse the FAT12/16 ones. Raw-drive images with byte pairs swapped (as some Atari card readers write them) are detected and handled. Partitions with a logical sector size above 512 bytes (Atari BGM partitions often use 8 KB) work. FAT32 and non-FAT partitions are listed but cannot be opened.
- **Add files / Add folder** copy from Windows into the current folder of the image. Names are shortened to 8.3 (`Sub Folder` becomes `SUBFOL~1`) and the report lists the renamed ones. Files that already exist are only replaced after a confirmation. **Extract** copies the ticked items to a Windows folder, **New folder**, **Rename** and **Delete** (with confirmation) work on the image itself.
- Writing goes straight into the image file. To avoid damage the editor refuses to write while any emulator instance is running, and refuses images that have a saved overlay (an `.hdo` side file of a profile): discard the overlay first, otherwise it would no longer match the image. Browsing is always allowed.
- Not covered: FAT32, long file names (ignored when reading, never written), `.msa` compressed floppies (open them as `.st`) and the Atari boot sector (new floppies are not bootable).

## MIDI (`midi.out`, `midi.in`)

The MIDI port of the ST/STE/TT ($FFFC04/06, 31250 baud) is connected to the Windows MIDI devices, so sequencers, trackers and games with MIDI music play through the built-in synthesizer (or a hardware/virtual device) and keyboards can play into them.

```json
"midi": { "out": "default", "in": "none" }
```

- `midi.out`: `default` (the Windows default output, normally *Microsoft GS Wavetable Synth*), `none`, or part of a device name (case-insensitive) or its number. Default `default`. The device is opened the first time the guest sends a MIDI byte, so programs that never use MIDI cost nothing.
- `midi.in`: `none` (default), or part of a device name or its number. Messages from that device reach the guest one byte per 320 µs, like the real line; a byte waits in a queue until the program has read the previous one.
- The Profiles page has both fields with the installed devices as suggestions. `wst_midi_probe` lists the devices and plays a test chord (`wst_midi_probe play [device]`, `wst_midi_probe listen [device] [seconds]`).
- **Roland MT-32 emulation (`midi.out`: `mt32`)**: the guest's MIDI goes to the built-in Munt synthesizer (libmt32emu, LGPL, `mt32emu-2.dll` next to the worker) instead of a Windows device, so games and sequencers written for an MT-32 or CM-32L sound with the right instruments. `midi.mt32Roms` is the folder with the ROM images (a control ROM and a PCM ROM, for example `MT32_CONTROL.ROM` + `MT32_PCM.ROM`, or the CM-32L pair; any file names, they are identified by content; WST does not include them). The output is mixed with the YM2149 and the STE DMA sound at 48 kHz, so the master volume applies. The Profiles page has the ROM folder field. With the ROMs missing the worker prints why and the music is silent.
- What goes out is a regular MIDI byte stream: running status, real-time bytes inside messages and SysEx are handled. Notes: the Windows GS synthesizer is General MIDI, so programs written for a Roland MT-32 or other modules will sound with the wrong instruments; Windows has no built-in MT-32. Timing follows the emulated machine (it is not buffered), so when the emulator cannot run at full speed the music slows down with it.

## Floppy images inside ZIP files

A `.zip` can be used wherever a floppy image is accepted (worker argument, drag and drop onto the window, the tray's file pickers, `storage.floppyA.path`): WST reads `.st`, `.msa` and `.stx` entries straight from the archive, nothing is extracted to disk. Stored and deflate entries are supported (no encryption, no ZIP64); the CRC-32 of each entry is checked.

- A ZIP without an entry name boots its **first** disk image in natural order (`DISK2` before `DISK10`). A path of the form `archive.zip|ENTRY.ST` names an entry (`storage.floppyA.path` accepts it).
- **Multi-disk games:** `Ctrl+PageDown` / `Ctrl+PageUp` in the emulator window put the next / previous image of the ZIP in A: (a notice shows `A: changing to NAME (2/3)`). Answer *No* to a "reboot?" prompt in the game as usual.
- **The archive is never modified.** Writes to a disk from a ZIP always go to an overlay (`overlays/<key>.st`, one per entry) even when the profile says `direct`; `readonly` still means no writes. "Delete cached changes" resets it.
- Not supported: nested archives, encrypted entries, ZIP64, and `.zip` in the Explorer association (use "Open with" or the command line; WST does not take over ZIP files).

### Programs inside a ZIP (`.prg`, `.app`, `.tos`, `.ttp`)

A ZIP that has **no floppy image** but a program (in the root or in any folder) runs that program: the archive is unpacked once into `<config>/zipcache/<archive>-<size>-<date>/` (all of it, so the program finds its data files) and the program starts from there exactly like a program in a normal folder (simple floppy pack or GEMDOS bridge, overlays for changes). Changing the archive unpacks it again and removes the old copy; the archive itself is never modified.

- Which program: the shallowest one, then the one named like the archive, then natural order. Use `archive.zip|folder/GAME.PRG` to pick another one.
- A ZIP with both floppy images and programs boots the floppy image unless `archive.zip|PROGRAM.PRG` names the program.
- Entries with `..`, absolute paths or drive letters are refused. A ZIP with a program is opened from Explorer ("Open with"), the tray or the command line; dropping it on a running window only accepts ZIPs with floppy images.

## Library (tray: "Games & software")

A catalogue of your games and software. **Categories** map names (Games, Utilities, Demos, DTP…) to folders of the computer; each category is scanned recursively for floppy images (`.st`, `.msa`, `.stx`), ZIP files with disk images and, if "Also list programs" is ticked, programs (`.prg`, `.app`, `.tos`, `.ttp`) and ZIPs that only hold programs. Nothing is copied or modified in those folders.

- Several dumps of one game and the disks of a multi-disk game become **one title** per category (the title comes from the file name: dump tags, `(1990)(Publisher)`, `[a]`, `Disk 1 of 3`, `_Dump0`, `.scp.HxC` are dropped, `Night Breed, The` becomes `The Night Breed`). The files of a title are listed in natural order and the first one is started; the details panel starts any of them.
- ZIPs with more than 24 disk images are treated as collections and skipped.
- Scans are asynchronous, show a progress bar with a percentage, can be **cancelled** and **resumed**: what was learned about ZIPs is kept in `<config>/library/scancache.json` (checked by size and date), and `library.json` records whether the last scan finished, so after a cancel (or closing the tray) the button reads "Resume scan" and carries on without re-reading the ZIPs already analysed.
- The list is kept in `<config>/library/library.json` (categories and titles). "Rescan" and "Save and scan" rebuild it; the scan runs in the background and the page shows its progress. Removing a category removes its titles.
- The page has a filter box and a category list; a click shows the files of the title, double click (or "Start") opens it like any file: the worker resolves the profile of the file kind, the folder and the program as usual.
- `wst_webui_dev <ui folder> <config folder>` serves the page on a loopback port for development.

### Cover art, descriptions and screenshots (ScreenScraper)

The library page can fetch the box art, a description (year, publisher, genre, players) and two screenshots of each title from [ScreenScraper](https://www.screenscraper.fr/). It only happens when you press **Fetch cover art and info** (for the selected category or for all of them).

- **Asynchronous, with progress, cancellable and resumable.** The lookup runs in the background; the page shows "N of M titles (x %)", a bar and a Cancel button. Everything is saved as it goes: each title is asked **once** (found or not found) and the answer is kept in `<config>/library/media/<id>/` (`info.json`, `cover.*`, `ss.*`, `title.*`) and `<config>/library/scrape.json`. Pressing the button again continues with what is left; "also try again the titles that were not found" repeats the ones that failed.
- **Quotas are respected.** One request at a time with a pause between requests; the daily request quota and the daily "not found" quota of the account are counted (the larger of our count and the server's), and the lookup stops by itself at 90 % of the requests and 80 % of the "not found" answers (other programs may share the account). If the server answers that a quota is used up, the lookup stops and does not ask anything more until the next day (French time). A busy server (HTTP 429) is waited out a few times and then the lookup stops with a message.
- **Account.** The program is registered with ScreenScraper (developer identity built in at build time, see below); you may add your own ScreenScraper user and password under "ScreenScraper account" to get your own, larger daily quota. The password is stored in `<config>/library/scraper.json` encrypted with DPAPI (only your Windows user can read it) and is only ever sent to ScreenScraper. "Test" checks the account and shows its quota.
- **Matching.** First by file name, then by searching the title (and shorter variants: without spaces, without the subtitle); a result is accepted only when its name matches the title.
- Images are kept small (box art is requested at 320 px wide); videos are not downloaded.
- **Build-time identity.** ScreenScraper wants every program registered. The developer id/password are not in the repository: put them in `scraper-dev.cmake` (git-ignored) as `set(WST_SS_DEVID "..." CACHE STRING "" FORCE)` and `set(WST_SS_DEVPASSWORD "..." CACHE STRING "" FORCE)`, or provide the environment variables `WST_SS_DEVID` / `WST_SS_DEVPASSWORD` (the GitHub workflow takes them from repository secrets of the same names). Without them the page says that cover art is not available in this build.

### Game collections inside a hard-disk image (PPERA style)

A category folder entry may be a **hard-disk image** (`.img .hd .hdf .vhd`, "Add disk image" in the category editor) instead of a folder. If the first partition has a `GAMELIST.TXT` (or `NEWLIST.TXT`) the library lists each game of it, in place and read only (a 7 GB image with ~2900 games takes about half a second):

- each line is `Title<flags>*D:\0\FOLDER`: the title is the real name, `D:` is the second partition (`C:` the first, and so on) and the flags say what the game supports (C colour, B monochrome, M mouse, J joystick, K keyboard), shown on the details panel as "Supports: …";
- `AKAGAMS.TXT` gives other names of a game ("Aigle D'Or" = "Golden Eagle"): they are kept as "Also known as" and are used when searching ScreenScraper;
- the starters of a game are its `.PRG/.APP/.TOS/.TTP` files in the folder (one level down if there are none); `RUNME.TOS` (the collection's own starter), then the one named like the folder, come first. Each starter is a "file" of the title with its own Start button.

Starting a game copies **its whole folder** (every sub folder, same names and structure) out of the image into `<config>/imgcache/<image>-<size>-<date>-<partition>-<hash>/` once (up to 256 MB; the 40 most recently prepared games are kept) and runs the starter from there exactly like a program in a normal folder: a small folder becomes a floppy pack, a bigger one uses the GEMDOS bridge (changes go to the usual overlays). The image itself is never opened for writing. The worker accepts the same thing on the command line: `worker "C:\x\GAMES.img|1:/0/1STDIVM|RUNME.TOS"` (partition number, folder in it, starter).

Category field **profile** (`Start with profile` in the editor): the named profile (a folder in `<config>/profiles`) used to start the titles of that category, e.g. a TOS 1.62 STE profile for games (`worker --profile-name`).

With TOS 1.x (not EmuTOS) the bridge now also answers `DESKTOP.INF` on the boot drive with the autorun line (`#Z`), because TOS 1.x reads that name where EmuTOS reads `EMUDESK.INF`. Before, a program too big for the 720K floppy pack did not start under TOS 1.62 (it stayed at the desktop).

Resuming a cover-art lookup: after a cancel, a stop (quota, network) or closing the tray, the button reads **"Resume: fetch the N titles still missing"** (for the selected category) and carries on with the titles not looked up yet; the status line says how many are still to do and why the last run stopped.
