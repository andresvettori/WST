# Auditorias de fase

Cada fase se audita al cerrarse: que esta completo, que permite avanzar, y que
queda diferido (con la fase donde se resuelve). Las auditorias son
acumulativas: una fase nueva no puede romper los gates de las anteriores
(`ctest` corre todo).

Metodo: gates automatizados (CTest) + corrida empirica de EmuTOS 192K (ST) y
256K/512K (STE) con `wst_core_smoke` y revision de accesos no mapeados.

## Auditoria Fase A (bus, memoria, reset) — 2026-12-22

Veredicto: **completa para el alcance MVP; permite avanzar.**

Verificado: perfiles RAM 512K/1M/2M/4M, MMU latch, mirror de vectores,
low-memory supervisor-only, ROM 192K@FC0000 / 256K+@E00000, cartucho/open bus,
void RAM, mascara 24 bits, BusError fuera de decode (EmuTOS lo usa al sondear
`$400000`, `$F000xx`, `$FFFE0x` y lo recibe como vector 2 correctamente).

Diferido (no bloquea; documentado):

| Item | Se resuelve en |
|---|---|
| `GenericPorts` (`$FF8000-$FFFEFF` no modelado) devuelve el ultimo valor escrito (log capado) en vez de BusError/open bus | Se reduce por fase: C (MFP/USART), C2 (ACIA), E (YM), F (DMA/FDC), G (STE). Al final de G se convierte en BusError |
| `SteShadow` (`$FF8C00-FF8FFF`, `$FF9200-FF93FF`) lee 0 | G |
| STE vs ST se decide por tamano de ROM (>=256K = STE) | H (perfil explicito en CLI/host) |
| MMU fisica real mas alla de ST 68000, TT/Falcon | Fuera de alcance |
| Frame de bus error exacto (`MOIRA_EMULATE_BUS_ERROR`) | Seguimiento (necesario solo si algun programa depende del frame) |
| CI/golden remoto | Seguimiento infra |

## Auditoria Fase B (reloj, GLUE, IRQ) — 2026-12-22

Veredicto: **completa para PAL/68000; permite avanzar.**

Verificado: 313x512 ciclos, HBL/VBL con latch hasta IACK, prioridades 6>4>2,
MFP (IER/IPR/ISR/IMR, EOI sw/auto, prioridad, in-service, GPIP/AER/DDR,
timers A-D, event/pulse A/B), DE real, Timer B por DE, STOP/wake, golden de 4
frames EmuTOS 192K. EmuTOS entra a handlers VBL.

Diferido:

| Item | Se resuelve en |
|---|---|
| NTSC 60 Hz / mono 71 Hz (el scheduler es solo PAL 50 Hz) | D (mono se renderiza sobre timing PAL; ver D) |
| Timing exacto al ciclo de posicion HBL/VBL y de Timer B vs Shifter | Seguimiento de D (raster) |
| Wait states por RAM/Shifter (contencion); `MOIRA_PRECISE_TIMING` | Seguimiento; hoy: instruccion redondeada a 4 ciclos + 4 por acceso MFP |
| USART del MFP (RSR/TSR/UDR, interrupciones rx/tx) | Fase C |
| GPIP de ACIA/FDC/etc. conectado a dispositivos | C2/F |
| Snapshots | Despues de H |

## Auditoria Fase C2 (ACIA 6850 + IKBD) — 2026-12-22

Veredicto: **completa para teclado/ratón/joystick; permite avanzar.**

Implementado: ACIA 6850 (status/control, master reset, RDRF/TDRE/OVRN, IRQ),
tiempos de byte a 7812.5 baud, IKBD HLE (reset 0xF1, ratón relativo, joystick
eventos/interrogación, reloj con hora del host, pause/disable), IRQ del ACIA
cableado a GPIP4 del MFP (active-low). `$FFFC08-$FFFDFF` lee `$FF` sin error
(como Hatari/esp32ste). Tests: `wst_phase_c2` (unit + entrega de IRQ con handler).

Diferido:

| Item | Se resuelve en |
|---|---|
| IKBD: modo ratón absoluto/keycode, scaling, threshold, load/read memory, status inquiries | Seguimiento (solo si algun programa lo usa) |
| MIDI ACIA solo TDRE, sin TX/RX real | Seguimiento |
| Overrun del ACIA no se modela (el IKBD espera a RDRF libre) | Seguimiento |
| Suma de movimiento de ratón a alta frecuencia: esp32ste suma deltas y envía cuando la línea está libre; aquí un paquete por llamada (se parte en ±127) | Revisar en H si el ratón de 1 kHz de Windows llena la cola |
| USART del MFP (RSR/TSR/UDR) | Seguimiento (Fase C) |

## Auditoria Fase D (Shifter/video) — 2026-12-22

Veredicto: **completa para ST/STE low/medium/high; permite avanzar.**

Implementado: registros (paleta ST 3 bit / STE 4 bit con bit LSB, base, línea,
modo, sync), contador de video legible, latch de base por frame, render por
línea desde el estado vigente (efectos raster/paleta por línea), 320x200 /
640x200 / 640x400, STE line offset y hscroll, framebuffer RGBA neutral al host
emitido una vez por frame. Golden: desktop EmuTOS 192K (con barra de menu y
puntero) tras 1000 frames; EmuTOS 256K STE llega al desktop.

Diferido:

| Item | Se resuelve en |
|---|---|
| Overscan (bordes abiertos), sync-scroll, 60 Hz/71 Hz reales | Seguimiento (demos); esp32ste `video.c` es la referencia |
| Mono se renderiza sobre timing PAL 50 Hz (2 filas por linea) | Seguimiento |
| Cambios de paleta dentro de la linea (mid-line): hoy por linea | Seguimiento |
| Contador de video aproximado por posicion de linea | Seguimiento |

## Auditoria Fases E y F (YM2149, DMA/WD1772) — 2026-12-22

Veredicto: **completas para el MVP de arranque y lectura/escritura de .ST.**

E: 3 tonos, ruido (LFSR 17 bit), envolvente (16 formas), mezclador, puertos A/B,
protocolo de bus ($FF8800 mirrors), salida a 48 kHz; Puerto A selecciona
unidad/lado del floppy. Test: frecuencia ~440 Hz, silencio, envolvente.

F: DMA (direccion, sector count, R/W toggle, estado), WD1772 tipo I/II/IV,
read/write sector multi-sector por DMA a RAM, INTRQ -> GPIP5, imagenes `.ST`
con geometria por BPB, escritura con flush al cerrar. Falla rapido (~10 ms) sin
disco en vez de 5 revoluciones. EmuTOS muestra Disk A/B.

Diferido:

| Item | Se resuelve en |
|---|---|
| Read address / read track / write track (formateo) reales, `.MSA`, `.STX` | Seguimiento; esp32ste `fdc.c`/`floppy.c` son la referencia |
| Timing de seek/spin-up aproximado; indice solo para status | Seguimiento |
| ACSI/IDE/SCSI (disco duro) | Seguimiento; hoy se usa floppy generado desde carpeta |
| Cambio de disco (WP toggle) en caliente | Seguimiento (H) |
| YM: sin ADC/filtro de salida, tablas de volumen calculadas (no medidas) | Seguimiento |

## Auditoria Fase G (STE) — 2026-12-22

Veredicto: **completa para boot STE y DMA sound basico; permite avanzar.**

Implementado: DMA sound (start/end/counter, loop, mono/estereo, 4 tasas,
evento de fin de frame -> Timer A), Microwire (transferencia 16 us, volumen
master/L/R), mezcla con YM a 48 kHz estereo, hscroll STE, Blitter completo
(portado de esp32ste, MIT: HOP/OP, skew, FXSR/NFSR, smudge, mascaras; tiempo de
bus cobrado a la CPU), joypads STE leen `$FF`. **Mapa de I/O por modelo** como
Hatari/esp32ste: hardware ausente (blitter en ST, Mega STE `$FFFE`, SCU TT,
FPU) -> BusError; esto corrigio el panic de EmuTOS 256K y el desktop del 192K
(el "blitter fantasma" de `GenericPorts` rompia la deteccion). `GenericPorts`
queda sin uso (cerrado el diferido de Fase A).

Diferido:

| Item | Se resuelve en |
|---|---|
| Blitter modo compartido (64 accesos por turno) y HOG: hoy todo instantaneo | Seguimiento |
| Mega STE (16 MHz, cache, SCU), TT, Falcon | Fuera de alcance |
| Perfil STE se elige por tamano de ROM; no hay seleccion explicita ST/STE/RAM por perfil | H/CLI |
| Audio: sin tasa 50066 exacta (6258<<n), sin filtros | Seguimiento |

## Auditoria Fase H (host SDL) — 2026-12-22

Veredicto: **MVP funcional; permite avanzar.**

`worker`: ventana SDL, frame a 50 Hz, escala 4:3, F11 pantalla completa,
raton capturado al click (F12 libera), teclado ST completo, audio estereo por
cola SDL, `--disk/--dir/programa`, `--frames N`. Verificado headless-ish
(sale limpio). No hay test automatico de la UI.

Diferido: captura/entrada absoluta de raton (integracion Windows sin captura),
gamepad->joystick, snapshots, seleccion de perfil por TOML (`profiles/`),
audio dinamico (resampling por drift), pausa al perder foco, escalado entero.

## Auditoria Fase I (ejecucion de programas) — 2026-12-22

Veredicto: **MVP por floppy FAT12 generado; el puente GEMDOS queda pendiente.**

`buildHostFloppy`: carpeta del host -> imagen 720K FAT12 (recursiva, nombres
8.3 con ~N), `\AUTO\WSTRUN.PRG` o autorun via `EMUDESK.INF` (`#Z`).
`worker programa.prg` lo usa. Verificado en EmuTOS 192K: un PRG TOS escribe un
marcador en RAM y imprime "Hello WST" (tests `wst_phase_i`, AUTO y autorun).

Diferido:

| Item | Se resuelve en |
|---|---|
| Escrituras del ST en el disco generado no vuelven a la carpeta del host | Siguiente: sync de vuelta o puente GEMDOS (esp32ste `gemdos.c` es la referencia: cartucho + trap hook) |
| Limite 720K (carpeta grande -> solo el programa) | Puente GEMDOS |
| Nombres largos solo mapeados, sin LFN en el ST | Puente GEMDOS |
| Autorun de programa GEM no probado con un .PRG GEM real | Probar con app GEM |
| stexec solo resuelve el path; no lanza el worker | Siguiente |

## Phase J (config profiles, .MSA) — audit

| Item | Status |
|---|---|
| `.MSA` read/unpack, repack on flush (direct), overlay sidecar, read-only (WP) | Done, tested (phase_f) |
| Layered JSON profiles (global/kind/program/CLI), atomic save | Done, tested (phase_j); see docs/config.md |
| Worker consumes rom/ram/scale/fullscreen/volume/captureMouse/floppyA | Done (no automated UI test) |
| `floppyB`, `drives` (host-folder roots), `model` | Parsed only; floppyB/drives pending (GEMDOS bridge, B: wiring) |
| `.STX`, MSA with non-zero start track partial writes | Deferred |

## Phase K (stexec + file associations) — audit

| Item | Status |
|---|---|
| `stexec <file> [worker opts]`: GUI-subsystem launcher, starts `worker.exe` detached from its own folder | Done (smoke-tested by hand) |
| One instance per program/image: named mutex per `programKey`; second launch focuses the first window and exits | Done (smoke-tested: 1 worker after 2 launches); bare desktop session is not locked |
| `stexec --register [--default]` / `--unregister`: per-user (HKCU) ProgIDs, "Open with" entries, previous default saved/restored | Done, registry logic tested on a scratch key (phase_k); real Explorer double-click not tested |
| Window title shows the program name | Done |
| ROM lookup relative to the exe/config dir (stexec changes cwd) + error dialog when missing | Done |
| Single `bin/` output dir so stexec finds worker.exe | Done |
| Tray app, instance list, worker<->tray IPC (named pipe) | Pending (next milestone) |
| Installer / icons for ProgIDs, ".app" association may be too broad | Deferred |

## Phase L (tray + control channel) — audit

| Item | Status |
|---|---|
| Worker control pipe `\\.\pipe\WST.worker.<pid>`: info/pause/resume/reset/close (CRLF tolerated) | Done; tested in-process (phase_l) and by hand against a real worker |
| `wst-tray`: notification-area icon, instance list with Show/Pause/Resume/Reset/Close, edit config, open config folder, start with Windows, "Open with" registration, single instance | Built; menu/UI **not** exercised by hand yet (only that it starts and stays resident) |
| `stexec` starts the tray automatically if not running | Done (verified: tray process appears) |
| Config UI | Interim: opens config.json in the default editor. **Decision: web UI served by the tray on 127.0.0.1** (see below) |
| Custom icons, tooltips with names, notifications | Deferred |

### Web configuration UI (decided, not implemented)
Tray hosts a loopback-only HTTP server (127.0.0.1, random port, per-session token required on every API call, Host/Origin check against DNS-rebinding/CSRF). Static SPA + JSON API:
`GET/PUT /api/config`, `/api/kinds/<k>`, `/api/programs/<key>`, `GET /api/instances`, `POST /api/instances/<pid>/<cmd>`, ROM detection, file/folder picker via native dialog (the browser cannot give real paths). Reuses `config.cpp` (validation) and the pipe protocol. Tray menu "Settings..." opens the browser (or a WebView2 window later).

## Phase M (web settings UI) — audit

| Item | Status |
|---|---|
| Loopback HTTP server in the tray (cpp-httplib), random port, per-session token, Host/Origin checks, no CORS, CSP | Done, tested (phase_m: 403 without token/with foreign Host or Origin) |
| API: profile GET/PUT per scope (global, game/gem/tos, program), resolved view, validation (400), instances list + pause/resume/reset/close, native file/folder picker | Done and tested except the picker dialog (needs a human) |
| UI (`src/tray/ui/index.html`, copied next to the exe): scopes, machine, storage (floppy A + mode, drive folders), video, audio, input, instances | Written; **JS not executed in a browser yet** (no node here) — needs a manual pass |
| Tray menu "Settings..." opens the UI in the default browser | Done (untested by click) |
| floppyB, model-dependent options, ROM auto-detect list, per-program list of known programs, WebView2 window, i18n | Deferred |
| Note: a profile layer that sets only the floppy mode (no path) is ignored by design | Documented limitation |

## Phase N (GEMDOS bridge) — audit

| Item | Status |
|---|---|
| Host folders as GEMDOS drives C:..P:, read-only flag per drive, 8.3 name mapping, case-insensitive lookup | Done (port of esp32ste gemdos.c, MIT) |
| Calls handled: Dfree, Dcreate, Ddelete, Dsetpath, Dgetpath, Fcreate, Fopen, Fclose, Fread, Fwrite, Fdelete, Fseek, Fattrib, Fsfirst/Fsnext, Frename, Fdatime, Pexec modes 0 and 3; Pterm closes the process's files. Everything else passes to TOS | Done; tested with a hand-assembled TOS program under real EmuTOS (phase_n: create/write/close, open/read/close, program started from C:) |
| Hook mechanism | Cartridge at $FA0000 (ca_init flag $08) + PC hook in `executeInstructions` replacing 2-byte NOPs (no illegal-opcode patching) |
| Autorun | Virtual `EMUDESK.INF` on the boot drive (`#Z 01 C:\X.PRG@`) — removes the 720K floppy limit |
| Boot drive | First mapped drive unless a floppy is in A: (games boot from A: as before) |
| Worker | Program folder becomes drive C: automatically; profile `storage.drives` honoured; `--dir` kept only as legacy floppy packer |
| Not done | Per-drive current dir after Dsetdrv changes by programs is TOS's (ok); label/volume, hidden/system attrs, Fdatime on dirs, Fsfirst with volume label, long-name collisions (two host files mapping to one 8.3 name resolve to the first), GEM apps with real windows not exercised, only the 192K ST ROM tested, STE ROM / 68000-only assumptions (6-byte exception frame) |
| Open risks | Games writing to C: write the host folder directly (no overlay yet); Pexec modes 4/5/6/7 and overlays are handled by TOS (fine), program-flag/TT-RAM ignored |

## Phase O (IKBD absolute mouse, integrated pointer) — audit

| Item | Status |
|---|---|
| IKBD modes relative / absolute (0x09, max X/Y, 0x0E load, 0x0F/0x10 origin, 0x07 button action, 0x0D interrogate) / keycode (0x0A) / off (0x12); absolute report `F7 buttons X.w Y.w` | Done, phase_o tests |
| Integrated pointer (`pointer_sync.h`): host cursor drives the Atari pointer over relative IKBD packets, homing after enter/resolution change/focus loss; absolute mode uses `mouseAbsoluteNormalized` | Done; logic unit-tested, NOT exercised interactively |
| F12 captures/releases; `captureMouse=true` starts captured | Done |
| Not done | 0x0C scale ignored (as the reference does), joystick/keycode-mode motion, interactive validation with GEM and games that read the mouse directly |

## Phase P (drive overlay, tray icon) — audit

| Item | Status |
|---|---|
| Overlay layer per drive: writes go to `upper`, lower folder untouched; copy-up on write-open/Fattrib/Frename source; whiteouts persisted in `.wst-whiteouts`; `.wst-opaque` for recreated dirs; merged Fsfirst listings | Done; phase_n runs a guest program and checks the real folder is unchanged and deletions persist across sessions |
| Config: `drives[].mode` direct/overlay/readonly (legacy `readOnly` read); worker maps overlay to `overlays/<key>-<letter>`; implicit program-folder drive is always overlay; web UI "Writes" select | Done |
| Tray icon: Fuji logo from `content/images/AtariFuji.svg`, drawn at runtime, gaps widened for 16 px | Done, judged by eye only |
| Not done | Renaming directories that exist in the lower layer (EACCDN), overlay size reporting, interactive web UI test (JS never run in a browser) |

## Phase Q (GEMDOS completeness pass) — audit

| Item | Status |
|---|---|
| Survey: main program of each `D:\Atari\GAMES` folder run 1200 frames under the bridge (overlay, `WST_GEMDOS_TRACE=1`) | 16 programs ran to the end without crash (rc=0); 3 folders had no .PRG/.TOS (CNC, prince_of_persia, road_runner: disk images or other layout) |
| GEMDOS calls seen passing through to TOS | Only memory/console/process calls (Malloc/Mfree/Mshrink/Mxalloc, Super, Cconws/Crawio, Dgetdrv/Dsetdrv, Fsetdta, Pexec modes other than 0/3). No file-related call was left unhandled |
| Errors returned by handled calls | Only expected ones: Fsfirst/Fopen/Fattrib file-not-found probing, Fsnext no-more-files, one Fseek past EOF (ERANGE, as the reference) |
| Directory operations | Rename, create and delete directories and files in `direct` mode (real folder) and `overlay` mode (renamed tree is built in the overlay, old one hidden by a whiteout); drive root cannot be renamed/deleted/chmod'ed; no rename into itself; target must not exist. Tested in phase_n (`testDirOps`) |
| Names | Host names that collapse to one 8.3 name get `~N` (`LONGNA~1.PRG`) consistently for lookup and listing |
| Attributes | Hidden/system/read-only from Windows file attributes; Fsfirst hides hidden/system entries unless the mask asks for them; Fattrib sets them (overlay: on the copy) |
| Found by the survey, not GEMDOS | Unmapped hardware: blitter registers ($FF8A00..), STE joypad ($FF9200..), Microwire/DMA sound ($FF8900..) accessed by some games; one write to $FFFA42 |
| Not done | Fdup/Fforce/Fcntl/Flock, volume labels, Fdatime on directories, MiNT calls, interactive confirmation that each game is playable (only that it boots to its first screens) |

## Phase R (STE model in the worker, STE joypad ports) — audit

| Item | Status |
|---|---|
| `machine.model` / `--model`: default EmuTOS 192K (ST) or 256K (STE) | Done; STE ROM boots and runs MERCHANT 600 frames |
| STE joypad ports `$FF9200-03` (row-select matrix, buttons, Pause/Option, keypad rows) and paddles `$FF9211/13/15/17` | Done (`atari_ste_pads.h`), bus-level test phase_p. Written from the documented register semantics (Hatari joy.c described, esp32ste only returns $FF); no code copied (Hatari is GPL) |
| Worker mapping (pad A): gamepad d-pad/stick, A=A, B=B, X=C, Y/Back=Option, Start=Pause, shoulders=* and #; keyboard joystick = directions + fire A. The IKBD joystick 1 keeps being fed in parallel | Done, not played on real hardware |
| Not done | Keypad digits 0-9 (no host mapping yet), pad B (second gamepad), byte-access bus error at `$FF9200` (Hatari raises one), light pen `$FF9220/22`, analog scaling for real sticks (digital min/centre/max only), no game that reads the pads was tried |

## Phase S2 (performance, video/audio API) — audit

| Item | Status |
|---|---|
| Measured (`--turbo`, 500 frames incl. start-up): Debug build 22-39 fps, Release build 69-85 fps; real time is 50 | The Debug build cannot keep real time, which is what produced choppy sound and frozen frames. Use `build/windows-msvc-release` |
| Video | SDL2 renderer on Direct3D 11 (`direct3d11` hint, falls back to SDL's default then software); the ST frame is rendered on the CPU by the Shifter model and uploaded as one texture per frame, scaling/presentation (vsync) on the GPU |
| Audio | SDL2 on WASAPI, 48 kHz 16-bit stereo, 1024-sample buffer; the machine produces the mix in lock-step with emulated cycles; ~100 ms queue limit |
| Not done | Emulation-speed-independent audio (the reference esp32ste synthesises from timestamped register events on a separate render side), adaptive pacing against the audio clock, GPU Shifter/blitter, a CI Release build |

## Phase T — Blitter bus sharing

- Reference: esp32ste `blitter.c` (MIT; semantics measured against Hatari). Reimplemented, not copied.
- Done: a blit's data is still computed when BUSY is set, but its time is now charged in turns:
  4 CPU cycles per blitter access; HOG mode all at once; shared mode 64 accesses per turn, BUSY
  stays set between turns. The 68000's turn ends after 64 of its bus accesses (approximated as
  one per 4 cycles of each instruction), or when it writes BUSY (TAS in TOS's VDI), which hands the
  bus back at once. A Y count written while the time runs starts a new blit; clearing BUSY stops it.
  A 68000 that runs no instruction for two line ends (STOP) gives the bus back. MFP GPIP 3 is low
  while the blitter runs (STE only).
- Test: `phase_g` `testBlitterSharing` (HOG clears at once; shared stays BUSY, then clears).
- Differences from the reference: the 68000's accesses are estimated from instruction cycles
  (reference counts real accesses via memory hooks); no per-blitter-line Timer B interplay.
- Not checked with a real STE game (`--model ste`).

## Phase U — Jagpad host mapping

- Done: second gamepad → STE pad B (hot-plug aware); Jagpad keypad 0-9 * # on the keyboard (STE + keyboard joystick on). Register side was Phase R.
- Not done: byte-access bus error at $FF9200 (Hatari does it); analog paddles stay digital; not verified with a real Jagpad game or a second physical pad.

## Phase V — STE GPIP 7 and DMA sound with real games

- Bug found with FASTER (Silly Venture 2024, STE only): once DMA sound played, EmuTOS's VBL monitor check (which undoes the STE's "GPIP 7 = monitor XOR DMA playing" by negating the read) saw a mono monitor and jumped to `swv_vec` → the machine restarted. We never inverted GPIP 7.
- Fix: STE `GPIP 7 = colour XOR (DMA playing)`, with a pulse back at each repeat-mode frame end (esp32ste's `st_update_gpip7`, Hatari's behaviour). FASTER now runs (1405 frames of DMA playback in 2500).
- Open: `PAC_STE.PRG` (STE, Mega STE/Falcon probes, needs ≥2 MB) stays black: its VBL handler's frame counter advances only once per ~20 frames; cause not found yet (Timer A/B interrupt load or timing?).
- Debug aids: `WST_FDC_TRACE`, `WST_IKBD_TRACE`, frame_dump `WST_BREAKROM/PCHIST/STACK/MFP/VID/PEEK/FIND/DASM`.

## Phase V (cont.) — FASTER sprite flicker

- Symptom (user): FASTER's car and moving objects flicker / vanish at times. Measured by counting the car's red pixels per frame: 3-4 glitchy frames in 50 (every ~15 frames) in the default build.
- Not the blitter model: blits per frame are identical with `WST_BLIT_INSTANT=1` (137 HOG blits/frame, ~6400 accesses = 16% of a frame), but with instant blits the glitches vanish too, i.e. the game is simply near its frame budget.
- CPU speed: `WST_CPU_SCALE=0.95` leaves 2 glitches in 60 frames, `0.9` none. Our 68000 rounds every instruction up to 4 cycles separately; the real ST pairs a trailing 2-cycle internal step with the next instruction's leading one (esp32ste `M68K_BUS_SLOTS` pairing, `slot_gaps()`: cmp.l+bne 16 not 20). Moira has no such per-opcode info, so we run slower than a real STE on loops.
- Open: implement slot pairing (needs per-opcode "ends with 2-cycle internal step" / "starts with one" classification, or per-bus-access alignment through Moira's `sync()`).

### Phase V (cont.) — 68000 pairing (Hatari reference)

- Implemented Hatari's `M68000_AddCyclesWithPairing` rule in `StMachine::executeInstructions`: if the previous
  instruction's raw cycles are 4n+2, the current one's are 4n+2 and the (previous, current) opcode families are in Hatari's
  `PairingArray` (EXG→DBcc/MOVE/MOVEA, CMP/CMPA/BTST→Bcc, MULU/MULS→MOVE.., ADD/SUB→MOVE, ABCD/SBCD→DBcc, shifts→...),
  2 cycles are subtracted. Families are decoded from the opcode in Moira's IRD before `execute()`. Reimplemented from the
  rule description only (Hatari is GPL); ASE source was not available on disk. `WST_NOPAIR=1` disables it (diagnostic).
- Effect is tiny (EmuTOS boot: +4 cycles over 4 frames, golden test updated to 641028 / PC $FC29C0).
- FASTER flicker is **not** fixed by pairing: car-pixel glitch frames stay ~4 per 60 (same with `WST_NOPAIR`), while
  `WST_CPU_SCALE=0.9` still removes them. So the 5–10 % deficit has another source (not rounding/pairing); open.

### Phase V (cont.) — ASE as reference (cloned from github.com/thebitculture/ase, architecture only, GPLv3)

- ASE builds Moira with `MOIRA_PRECISE_TIMING=true` (each bus access lands at its real cycle inside the instruction).
  We now do too (`target_compile_definitions(moira PUBLIC MOIRA_PRECISE_TIMING=true)` in the root CMakeLists). Total
  instruction cycles are unchanged; golden test adjusted (641024 / PC $FC29BE).
- ASE's bus model (`Memory.ApplyBusWait`): no per-instruction rounding; every CPU RAM/IO access is aligned to the 4-cycle
  grid (2-cycle wait if misaligned), ROM exempt, MFP +4, ACIA waits for the E clock (CPU/10) then +6. Implemented as an
  opt-in experiment, `WST_ASEBUS=1` (`StMachine::alignBus`); default stays the Hatari-like per-instruction rounding + pairing.
- FASTER car glitch frames: identical (~4/60) with default, `WST_NOPAIR` and `WST_ASEBUS`. So neither rounding, pairing
  nor access alignment explain it. ASE's blitter differs in one way worth trying: the CPU keeps executing its internal
  cycles in parallel with a blit (stalls only at its next bus access), and counts CPU *accesses* (not cycles) for the
  shared-mode 64-access hand-back (`NoteCpuBusAccess`); we charge by elapsed time. Access counts per word match ours.
- Blitter/CPU overlap (ASE style) measured, not implemented: after the write that starts a blit, FASTER's instruction has
  on average 6 cycles left (`move.b d6,(a6)`-like), and its next prefetch needs the bus anyway, so the overlap is worth
  <1000 cycles/frame (~0.5 %) against the 5-10 % needed. The FASTER flicker cause is still open.
- FASTER long-instruction survey (frames 2990-3050): ~109k instruction cycles/frame; instructions >=40 cycles are almost
  all MOVEM (avg 80 cycles, ~4.8k cycles/frame = 3 %); MULU/MULS/DIV are negligible. So CPU_SCALE's effect came from
  scaling `pendingWait_`, which includes the blit time. Splitting the scales: CPU-only 0.9 still glitches (3/60);
  **blit time x0.9 (or x0.8) removes every glitch**. The blit's access counts equal ASE's (same src/dst need tables), so the
  extra cost is in the time per access / bus hand-back, not the number of accesses. Open: compare HOG time per blit with
  Hatari (arbitration, per-line overhead) and CPU-access-count based hand-back in shared mode.
- Hatari blitter.c (web, first ~70 % read): 4 CPU cycles per blitter bus read and per write; +4 cycles to take the bus and
  +4 to give it back (8 to take on Mega STE); no per-line or per-FXSR/NFSR overhead beyond the extra FXSR read; in
  non-cycle-exact mode blit cycles are simply added to the main counter (no CPU overlap; overlap exists only in CE mode).
  So we charge the same or slightly *less* than Hatari (we omit the 2x4 arbitration cycles in HOG). Over-charging the blit
  is therefore not the cause; the 0.9 blit-scale only compensates for something else (e.g. FASTER's frame budget vs. our
  VBL/blit interleaving). Cause still open.
- FASTER per-frame budget (frames 2996-3029, 160 256 cycles/frame): CPU instructions ~108k + blit wait ~46k + rounding/
  line-end ~5k = the whole frame; the CPU is never in STOP (it busy-waits). Every 15th frame (3004, 3019) has ~57k blit
  wait and ~99k CPU (+11k blit) and the *following* frame (3005, 3020) is the one with the glitch (car red pixels 114/274).
  So the game is saturated and a periodic heavy frame overruns by a few %. Blit wait is ~29 % of the frame (~11.5k
  accesses); per-access cost matches Hatari/ASE. Remaining suspects: the game picks a different code path on real
  hardware (e.g. machine/blitter-speed detection), or an unmodelled real-chip effect; not resolved.
- ASE comparison (ASE built from source and run with FASTER; no flicker there): per-frame blit accesses are the same
  (~11.3k vs ~11.5k, same 15-frame heavy-frame cycle, ASE peaks even higher), so budget/blit cost is not the difference.
  Ruled out by experiment: RAM size (only moves the screen addresses; 2 MB vs 4 MB glitch counts are phase noise),
  per-instruction rounding/pairing, ASE-style per-access bus alignment (`WST_ASEBUS`), blitter/CPU overlap, rendering each
  line at its end like ASE (`WST_RENDER_LATE` experiment, reverted). Constants of video lines/DE match ASE.
  Known unported ASE details: DMA-sound FIFO refilled once per line at cycle 376 with the frame end on the last fetch,
  Timer B event at DE-stop+24, video counter lag of 8 cycles, 4-cycle arbitration in/out of each blit.

### Phase V (cont.) — blit-by-blit comparison with ASE (FASTER)

Method: log `xcount ycount op hop` and the position inside the frame (line*512+cycle) of every blit start, in ASE
(local instrumented build) and in WST (`WST_BLITSEQ=1 wst_frame_dump`), same ROM/disk.
- The two blit streams are **identical** (292 850 blits from boot, then identical again after one 24-blit difference in a
  VBL-paced loop, 26 k more) and every VBL falls between the same two blits in both for 213 consecutive frames. Game
  logic and per-frame work are the same; the glitch is not a workload difference.
- Timing: WST reached each blit ~0.8 % *earlier* in the frame (+850 cycles at the end). Cause: ASE/Hatari charge bus
  arbitration per blitter burst (4 cycles in, 4 out) which WST did not. Net cost to the CPU is 4 cycles per burst (the CPU
  keeps running while the bus is requested); with `kArb = 4` WST blit starts are within ±50 cycles of ASE's.
- ASE charges 8 extra cycles for the MFP interrupt acknowledge (56 cycles per MFP interrupt, not Moira's 44; Hatari
  CPU_IACK_CYCLES_MFP). Added (`readIrqVector`).
- MOIRA_PRECISE_TIMING=true (as ASE) is now on.
- Glitches remain (3 frames per 60 at 2 MB, every 15th frame, same period in the whole gameplay from frame 2929 on, so it
  is not Timer C phase either: shifting the boot by up to 33k cycles changes nothing). Timer B interrupts land on the same
  cycles in both emulators; Timer C interrupts differ in phase because the runs are at different absolute times.
  Still open. Diagnostics left in: `WST_BLITSEQ` (blit + IRQ trace), `WST_BLIT_ARB`, `WST_RED_FROM`.

### Phase V (cont.) — FASTER flicker: root cause found (STE video counter writes)

Per-line comparison against ASE (RL = line address + hash of the 160 bytes the renderer reads): in the glitch frames the
two emulators rendered different *pages* (WST $1E8000, ASE $1F8000), and WST's game drew into the page it was displaying
(179 blits into the displayed page, 68 after the beam had passed). Both logs showed the same writes just after the VBL
(line ~19, before the picture starts at line 63): `$FF8201/03/0D` (base) **and `$FF8205/07/09` (video counter)**. The STE
counter is writable and the page flip works through it; WST ignored writes to it (the frame's page was latched from the base
at line 0 only). ASE moves the counter at once if the display of the line has not started (VideoTiming.OnVideoCounterWrite).
Fix: `AtariShifter::write` handles $FF8205/07/09 (STE only): the line address becomes the written value minus the bytes of
the line already fetched, and the frame base is rebased so later lines and reads continue from it. Result on FASTER (60
frames of gameplay): 2 MB 60/60 frames complete (before ~3 glitches), 4 MB no flicker. Test: `testVideoCounterWrite`.
Earlier suspects (CPU speed, rounding/pairing, blitter overlap, ...) were wrong: the blit/VBL stream was identical.
Also kept: blit bus arbitration 4 cycles/burst and MFP IACK +8 (both verified against ASE timings).
Diagnostics left: `WST_BLITSEQ` (blits, VBL, counter writes, per-line RL/RX), used with an instrumented ASE build.

### Phase V (cont.) — FASTER intro: raster palette + blitter writes to the shifter

User report: the FASTER title was dark and garbled in WST, bright in ASE (same palette registers in both at the frame level).
Causes, found by logging ASE's palette writes and blits (the title blits palette tables into $FF8240):
1. `BlitBus::write16` only wrote RAM: blitter writes to the video registers/palette ($FF8200-$FF82FF) were dropped, so
   the game's palette loads never arrived and the screen kept the dark boot palette. Now routed through the normal I/O
   write path, stamped with the beam cycle at which the blitter does each access (start + 4 per access).
2. The renderer used one palette per line. Now the palette at line start (`startLine`) is kept and the writes of the line
   are replayed at the pixel where they happened (ASE/Hatari: write lead of 27 pixels), so >16 colours per line and
   fast palette splits work. Test: `testRasterPalette`.
Result: the title matches ASE's screenshot (white car, orange/cyan streaks); gameplay unchanged (60/60 frames at 2 MB).

## Auditoría: PAC_STE (PAC-MANIA STE) tras video counter / raster palette / blitter→shifter

- Antes: pantalla negra. Ahora (2 MB y 4 MB, EmuTOS 1.4, `WST_HOSTDIR`+`WST_AUTORUN`): dibuja la tabla de récords (frame 1500) y la pantalla de título "PAC-MANIA" (frame 3000).
- Causa probable: las mismas correcciones de FASTER (contador de video STE escribible, paleta por línea, escrituras del blitter a registros del shifter).
- Pendiente: probar entrada ($FF9200 joypad) y DMA sound en juego real (dmaplay_frames=0 en los frames medidos sin input, solo título).

## Auditoría: DMA sound — $FF8901 solo arranca frame en el flanco 0→1
- ASE (`SetControl`) y el hardware: escribir play=1 con la reproducción ya activa no hace nada (los replayers por VBL reescriben $01 cada frame). WST reiniciaba el contador a `start` en cada escritura → ahora solo en el flanco; start==end sin repeat apaga de inmediato. ctest 14/14.
- PAC_STE (headless, fuego desde frame 1000): YM RMS≈1000 y DMA RMS≈2000 durante la partida; el título (frames 673–1327) es silencioso en WST (el juego solo inicia DMA a partir de 1327). Pendiente: confirmar contra ASE si el título/juego tiene música y por qué canal (YM o DMA).
- Diagnósticos nuevos: `WST_YMTRACE` (frame_dump: estado YM/DMA y RMS por 300 frames), `WST_SNDTRACE` (escrituras a $FF89xx).

## Auditoría: overscan vertical (borde superior e inferior) — PAC_STE
- Síntoma: el menú "1 - START GAME / H - HIGH SCORES / M - MUSIC ON/OFF" de PAC_STE no se veía: estaba en líneas >200. ASE muestra ~288 líneas visibles; WST solo 200.
- Traza (`WST_SYNCTRACE`): el juego escribe $FF820A=00 (60 Hz) en la línea 32 y vuelve a 02 en la misma línea → **borde superior** (display empieza en 34 en lugar de 63); además otro pulso cerca de la línea 262 abre el inferior. Resultado 274 líneas (34..307), como ASE.
- Implementado como ASE `VideoTiming.OnSyncWrite`: pulso 60 Hz con display apagado en líneas 32–35 → `topOpen_` (primera línea DE=34); pulso 60 Hz en 261–263 → `bottomOpen_` (última línea DE=307, límite de seguridad de ASE). Ambos flags se limpian cada frame. El DE de Timer B, la posición del contador de video y `renderLine` usan `firstDeLine()/lastDeLine()`; el framebuffer crece hasta `linesRendered_` (>200) y el worker mantiene la forma del píxel (aspecto 4/3 × altura/200).
- Pendiente (no implementado): bordes laterales (línea de 230 bytes, cambio 50/60 Hz en ciclos 376/…, 'left border' con resolución), sync-scroll, 'stabilizer'/'Mode switch' y borde superior en 50 Hz con cambio de resolución; ASE modela los laterales con `DE_START_LEFT_OPEN=4` / `DE_STOP_RIGHT_OPEN=464`.
- Tests: `testOverscanHeight`, `testDmaPlayEdge` en phase_g; ctest 14/14.

## Verificación: tecla M (Music On/Off) de PAC_STE en WST
- Headless (`WST_KEYS=32` en el título, frame 800, fuego en 1000): sin M → YM RMS≈1000 + DMA≈2200; con una M → YM=0 (solo efectos DMA); con dos M → vuelve la música. Pulsaciones de 1 a 10 frames funcionan igual. Es decir, el juego recibe la M y alterna la música YM; el efecto se oye al empezar la partida (en el título no suena nada que apagar).
- Mapeo del worker revisado: SDL_SCANCODE_M→0x32, sin captura por el modo joystick de teclado; repeticiones SDL ignoradas.
- Nuevos diagnósticos en frame_dump: `WST_KEYS` (lista hex de scancodes, uno cada 100 frames desde `WST_KEYF`, `WST_HOLD` frames), `WST_JOYF`.

## Auditoría: overscan horizontal (bordes izquierdo y derecho)
- Referencia: ASE `VideoTiming` (`DetectLeftOpen`, `LineDeStop`, `ResolveLine`, ventana visible ciclos 8..424). Ningún juego de la colección del usuario usa bordes laterales (solo overscan vertical: PAC_STE y Donkey Kong Jr.), así que se verificó con tests, FASTER (395 rojos 60/60) y PAC_STE sin regresión.
- GLUE (`StMachine`): se guardan las escrituras a $FF820A de la línea (`lineSync_`, ciclo+valor) y la frecuencia al inicio de línea. Al ciclo 376 se decide la ventana DE: borde izquierdo abierto = pulso 60→50 Hz antes del ciclo 56 (DE empieza en 4); 60 Hz visto en 372 = línea de 60 Hz (DE 52..372); 60 Hz visto en 376 pero no en 372 = borde derecho abierto (DE hasta 464). Con borde derecho abierto el render y el evento de Timer B se aplazan a 464.
- Shifter: el lienzo es la ventana visible 416 px (low) / 832 px (medium), `kMaxWidth` = 832; una línea de low-res lee `(deStop-deStart)/2` bytes (160 normal, 186 izq., 204 der., 230 ambos). El borde se pinta con el color 0. Si en el frame no se abrió ningún borde lateral, se recorta a 320/640 como antes (sin cambios visibles); si se abrió alguno, el frame se publica ancho (416/832) y el worker conserva la forma del píxel (aspecto 4/3 × ancho/320 × alto/200).
- Contador de video: `setScanPosition` usa la dirección real de inicio de cada línea (`lineStart_`/`lineBytes_`) en lugar de base+línea*stride; tras el DE de una línea ya leída el contador queda al final de la línea; una escritura al contador después de leer la línea fija el inicio de la siguiente (ASE: reemplaza el avance de fin de línea).
- No implementado: 16 píxeles extra a la izquierda STE (`_wideLeft`, truco $FF8264/$FF8265), cambios de resolución a mitad de línea (estabilizador), línea de 224 ciclos por conmutación a alta, Timer B +24 ciclos, sync-scroll con acortamiento de línea (508/512).
- Tests (phase_g): `testSideBordersShifter` (bytes y ancho) y `testSideBordersMachine` (programa 68000 que pulsa $FF820A con periodo ~518 ciclos barre todos los ciclos de la línea y produce frames de 416 px). ctest 14/14. Diagnóstico: `wst_frame_dump` imprime `wideframes/maxW/maxH`.

## Auditoría: overscan avanzado (resolución a mitad de línea, 508/512, Timer B +24, 16 px STE) — NextST y demos
- Caso de prueba: NextST 0.33 (`NXCOL33.PRG`, release pública de ForgottenFutureStudio/NextST, sha256 27a6a0e9…ae2e). Modo "NextST Full" = 832×274 con los cuatro bordes abiertos. Antes salía roto (640×274 con basura); ahora sale limpio a 832×274 (modo por defecto 640×245 también bien).
- Traza (`WST_SYNCTRACE`, `WST_DEDBG=<vbl>`): por línea hace R(hi)=2 al final de la línea anterior (≥502) y R=1 hacia el ciclo 6–10 (borde izquierdo por conmutación de resolución), S=0 en ~374 y S=2 en ~382 (borde derecho por sync) y un pulso hi 442–454 (sin efecto en los bytes leídos; con corte "stop middle" la imagen se rompe, por eso solo se aplica a conmutaciones antes del ciclo 376).
- Hallazgo clave: el contador de vídeo que lee la CPU ($FF8205/07/09) iba sin retraso. Se añadió `kCounterLag` (Hatari/ASE usan 8 medido al final del acceso; el callback de lectura de Moira cae antes dentro del acceso y el código de sincronización de NextST engancha el patrón completo solo con 4; 0 y 8 caen en otras fases). Ajustable con `WST_CLAG`. La lectura se estampa ahora con el reloj dentro de la instrucción (como las escrituras); FASTER sigue en 395/395 con 0, 4 y 8.
- Nuevo en el GLUE (`StMachine`): historial por línea de escrituras a $FF820A y $FF8260; `lineLatched60()` (largo de línea 508/512 latcheado en el ciclo 56, ASE `LineLatched60`); `detectLeftOpenByRes()` (hi-res al final de la línea anterior y salida a >4 y ≤40 ciclos → DE desde el ciclo 4, Hatari `LEFT_OFF_MED`); `stopMiddleCycle()` (hi-res con el display encendido y antes de 376 detiene el DE); 16 px extra STE a la izquierda (`$FF8264`=0 en ≤40 ciclos tras `$FF8265`≠0: DE 16 ciclos antes en baja, 8 en media); Timer B recibe el fin del DE +24 ciclos (400 / 488 con borde derecho abierto); `estDeStart()` para que el contador visible arranque en el ciclo real.
- Shifter: `$FF8264` (sin prefetch) y `$FF8265` (con prefetch de una palabra por plano) distinguidos; `setScanPosition` usa retraso y arranque reales.
- Pruebas: phase_g `testGlueBorders` (508 ciclos, borde izq. por res.), `testWideLeftSte`; phase_b: el evento de Timer B llega 24 ciclos después del fin del DE (golden 641024/1252/FC29BE sin cambios con la ROM del test). ctest 14/14.
- Demos de D:\ATARI\SD_BACKUP\E10\DEMOS (frame_dump 1500 frames): usan overscan SPOON (416×245, bordes laterales), PULSE1MB y VANEIJKC (274 líneas) y POV112 (245). SPOON (efecto que barre la posición de los pulsos 8 ciclos por línea, cuñas diagonales) queda con aspecto de ruido: sin referencia visual todavía (comparar con ASE).
- No implementado: línea de 224 ciclos al pasar a alta en monocromo/color, "stabiliser" con corrimientos de 1–13 píxeles de Hatari, hscroll del STE con $FF8264 distinto de 0, líneas vacías/blank, sync-scroll con corrimiento por parada del shifter (res=3).

## Overscan (cont.) — Hatari GLUE rules, SPOON investigation

- Hatari ARM64 built locally (llvm-mingw, `C:\Users\a_vet\hatari-arm64\build-hatari.bat`) and used as reference: SPOON.MSA renders cleanly there (bubble background, right-hand strip); in WST it is still colour noise, also with borders closed (320x200), so the cause is not only overscan.
- The CHK/bus-error at `$4B2`/`$4FE` that WST prints for SPOON is NOT a bug: Hatari's debugger (`--parse` + `b pc=$4AE :trace`) hits the same `$4AE` jump and the same bus error write at PC=$4B2 (the demo's own trick).
- Implemented from Hatari `video.c` (semantics only): (1) a switch to high resolution 50..10 cycles before the line end makes the NEXT line empty (no data, no video counter advance, no Timer B); (2) hi-res written while the display is on at cycle <=164 stops the display at 164 (cancelled if low res returns by 164); written after 164 it removes the right border (line fetched to cycle 508, 226 bytes) and the next line opens its left border (Hatari RIGHT_OFF_FULL + LEFT_OFF).
- Diagnostics: `WST_EXCDBG` (stacked PC/SR of exceptions, IRQ level), `WST_TRACEAT=<hexpc>` in frame_dump (last PCs + disassembly before reaching a PC).
- Verified: ctest 14/14, NextST Full 832x274 byte-identical to before. SPOON still unresolved.

## Overscan (cont.) — Hatari pixel-shift tricks and early blank lines

- Shifter: `setFrameShift/setLineShift/adjustCounter` (Hatari `DisplayPixelShift` + counter deltas). >0 skips pixels at the left, <0 adds blanks; frame shift lasts to the end of the frame.
- GLUE: shifter stop/restart (res 3 written at >=64, restored at >=72 within 32 cycles; d=(Δ rounded up to 4) mod 16 -> shift -12/0/-4/-8, counter -6/0/-2/-4), medium written at cycle 84 and low at 100/104/92/96 -> shift +13/+9/+5/+1 with counter 0/-2/-4/-6, "stabiliser" (hi -> med -> low at 16/20/24/28/32 -> shift 0/13/9/5/1 on that line), and an early hi-res write (cycles 5..56) not cancelled in time (28 / 56) makes the line empty (no data, no counter advance).
- Semantics from Hatari `video.c` (via a read-through); the direction of the pixel shift is my reading of the shift sign (positive = picture moves left) and is unverified against Hatari output.
- Not implemented: 224-cycle (71 Hz) line timing on a colour monitor, byte-exact VideoOffset of LEFT_OFF_MED lines, ASE's DMA FIFO per-line refill; the display-window decision is still skipped when hi-res is active exactly at cycle 376.
- Verified: ctest, NextST Full byte-identical; SPOON still noise (data problem, see previous note).

## SPOON investigation (Hatari comparison) — YM2149 wait states

- Reference runs with the local Hatari ARM64 (`--trace video_sync,video_res`, `--parse` + `b pc=... :file`): the demo's texture memory ($58000..) is byte-identical to Hatari's, the palette too; the difference is timing.
- Found: SPOON's overscan loop touches the YM2149 ($FF8800, movep.l / move.l). Hatari's loop is exactly 512 cycles/line (sync at 376/392 every line); WST's drifted 8 cycles/line. Fix (esp32ste's measured rule): +1 wait state per YM access (even addresses = one access per word), then the instruction rounds to whole 4-cycle bus slots. The sweep is gone (pulses now line-stable).
- Still different: the first sync pulses of a frame fall ~3 lines later than Hatari's (WST top pulse at line 36 vs Hatari line 33), so the demo's top border is not opened in WST and its later phases are offset by a constant (+190 cycles). The demo syncs on the video counter low byte (`$FF8209`) wrapping at 256-byte boundaries ($268C routine) and on its first non-zero value ($2A5A); the counter model (2 bytes / 4 cycles, lag) matches Hatari's rule, so the remaining suspect is the exact line/byte accounting of earlier lines (borders/blank lines) that the counter wraps depend on.
- Diagnostics added: `WST_WATCHW=<hexaddr>` (writes with pc/line/cycle), `WST_DUMP=<addr>:<len>`, richer `WST_RDDBG`, `WST_DASM` now 80 instructions.
- Verified: ctest 14/14, NextST Full byte-identical. SPOON still noise.

## SPOON investigation (cont.) — YM word waits, counter lag

- Hatari (`--trace video_border_h`) shows SPOON's frames with lines 40+ at `4<->460` (left+right open); with the YM fix WST's loop at `$D1CC` now takes 512 cycles per line (measured with `WST_ITERAT=<pc>`: per-instruction cycles), like Hatari's.
- YM2149 wait states: byte access (movep) +1, word access +2 (indexed `move.l d(An,Xn),(A5)` lands off the 4-cycle slot), then rounded to the 4-cycle bus slot.
- With the counter lag at 8 (Hatari's constant: `FrameCycles - 8`), 238 of 245 lines of that SPOON frame open both borders and the bubble texture appears (`WST_CLAG=8`). NextST (same `move.b (A5),D3 / beq / sub.w / lsl.l` sync loop) only locks with 4. The default stays 4; the difference between both demos' counter phase is open (suspects: counter start for 60 Hz / top-border lines, Hatari's `LEFT_OFF` counter `-2` rule, the exact access offset of the read).
- Diagnostics: `WST_ITERAT=<hexpc>` (cycles per instruction from that PC), `WST_CLAGL` (lag for left-open lines).

## SPOON investigation (cont.) — video counter restart at line 310/260

- Measured in Hatari with its debugger (`b pc=... :file` + `r`): SPOON's counter-sync routine `$268C` exits at HBL 310 (cycle ~92), and its top-border pulse sits in HBL 33. WST ran both 3 lines later: the video counter reloaded from the base registers at the vertical sync (line 0), while Hatari/hardware reload it at line 310 (50 Hz) / 260 (60 Hz), cycle 60 (STE) / 56 (ST) (`RestartVideoCounter`). Implemented: `AtariShifter::restartCounter()` (the counter holds the base until the next frame), called from the GLUE at that line/cycle; the frame's base is the value latched there.
- Result: the sync loop now exits at line 34 like Hatari, the top pulse falls in line 33, the top border opens, and the exit value of `$FF8209` follows Hatari's relation `D0 = (LineCycles - 76) / 2` exactly with lag 4 (`WST_PCPROBE=<pc>:<dreg>` prints line/cycle/Dn each time the PC reaches an address).
- SPOON with `WST_CLAG=8` now renders the bubble texture over 416x274 (top+bottom border, both side borders) with a noisy strip on the left; with the default lag 4 the frame is empty (blank lines rule). NextST Full unchanged (832x274 byte-identical) only with lag 4; with 8 it does not lock. Still open: why the same `move.b (A5),D3/beq/sub.w/lsl.l` loop locks at different lags (remaining 4-cycle difference in some timing).

## SPOON vs NextST lag (cont.)

- The first SPOON frame's pulse stream (sync/res writes, line/cycle) now has the same structure as Hatari's (same order, same lines); with lag 4 every write is 2 cycles earlier than Hatari's, with lag 8 two cycles later (Hatari sits between). `WST_STAMP=<n>` (cycle offset of sync/res write stamps) has no effect on either demo.
- Grid over `WST_CLAG` 4..8: NextST Full locks for lag <= 6 and SPOON opens its borders for lag >= 7: the same quantization boundary of the counter (2 bytes / 4 cycles) flips in opposite directions. Disabling the pairing (`WST_NOPAIR`) does not change this. Not resolved; default stays 4. Hatari measurements of NextST Full could not be taken (a key could not be injected into Hatari's window to select mode 5).

### Counter-read log (WST_RDDBG) and lag grid, SPOON vs NextST
- `WST_RDDBG` now prints after the counter is updated (value actually returned) with line, line cycle and `deStart`.
- SPOON sync pass at line 34 (`$2A5A`): lag 4 and lag 8 return the same counter value (`D0=6`) but the exit read lands at cycle 74 vs 78, i.e. the whole program runs 4 cycles later against the beam; Hatari lies between (writes 2 cycles from each).
- ASE reads the counter with `VideoCounterLag=8` and the same 2 bytes/4 cycles formula as WST, so the lag itself is not what differs from ASE.
- Grid `WST_CLAG` x `WST_CLAGL` (NextST Full byte-identical to the lag-4 baseline / SPOON with border texture): NextST locks for CLAG<=6 with any CLAGL tested (0,8,12); SPOON shows the bubble texture with CLAG=8 and CLAGL 4 or 12 (images differ slightly between them); CLAG 6 + `WST_STAMP=2` gives noise for SPOON. No single setting satisfies both yet; default stays 4/4.

### Cycle-by-cycle comparison with Hatari (NextST Full and SPOON)
- Hatari NextST Full captured by posting WM_KEYDOWN '5' to the Hatari window (`--trace video_sync,video_res --run-vbls`). Steady-state line (37..40): Hatari res=1@12, sync=0@376, sync=2@384, res=2@444, res=1@456, res=2@512. WST (lag 4): 10, 374, 382, 442, 454, 510: exactly 2 cycles earlier on every write (Hatari stamps writes 2 cycles later).
- Hatari SPOON steady line (52,53): sync=0@376, sync=2@392, res=1@440, res=0@456, res=2@508, res=0@524. WST: lag 4 or 6 -> 370/386/434/450/502/518 (6 earlier); lag 8 or 10 -> 374/390/438/454/506 (2 earlier, the same offset as NextST).
- Both sync loops read at cycle = 2 (mod 4) of the line. Writes after the compensation sit at `((x-L-56) mod 4) + L + C`: a 4-cycle step between L=6 and L=7. The constant C differs by 4 between the two programs in WST but not in Hatari (both 376), so some instruction between the loop exit and the first write costs 4 cycles differently in WST than in Hatari. Next step: compare the per-instruction cycle cost of that stretch.

### Per-instruction cost of SPOON's sync-exit stretch: WST vs Hatari
- Hatari measured with breakpoints `b pc=$X :once :trace :file f` where f has `e LineCycles` (prints the line cycle without stopping; the last breakpoint uses `q`). Instruction costs from the sync exit (`$2A5E`) to `$2B40`: sub.w 4, lsl.l 8 (D1=0 there), moveq 4, nop 4, bra 12, tst.b 8, bne 8, 6x nop 24, bra 12, move.w (A6)+ 8, move.l ($4,A4,D1.w),(A5) 32, move.l ($0,A4,D1.w),D1 20, movep.l D1,($0,A5) 28, 2x nop 8, move.b ($1,A0),D1 12, ext.w 4, neg.w 4, move.w D1,$2aa0.l 16. WST (`WST_ITERAT=2A5A`) gives exactly the same numbers (YM instructions 32/28 included): the stretch is not the source of the 4-cycle difference.
- Hatari's read at the exit: instruction starts at line cycle 80 (sub.w at 96), D0=10: `(84-8-56)/2`, i.e. Hatari stamps the read at start+4 (beginning of the read bus cycle). WST stamps it at start+2 (callback inside the access), so Hatari's lag 8 corresponds to WST lag 6.
- Hatari YM wait states (`PSG_WaitState`): 4 cycles for the first YM access of each instruction, nothing for further accesses (movem adds 4 per 4th access). WST: +1 per byte access / +2 per word access, then rounds to 4. Same totals on SPOON's instructions.
- Conclusion: the remaining 4-cycle gap for SPOON at the Hatari-equivalent lag 6 comes from the phase with which the program enters the line-34 sync loop (previous sync/counter-restart chain), not from instruction costs.

### Video counter frozen after the last display line (SPOON sync chain vs Hatari)
- Hatari sync-chain measurements (SPOON, breakpoints with `e LineCycles/HBL/($ff8209).b`): at line 310 the counter-wait loop (`$269C`) sees the counter low byte already 0 (end value `$049E00` = base `$042100` + 200 lines x 160) and polls with a 48-cycle period (`movep` at line cycles 16, 64), leaving through the video-counter restart; the `$2940` sync loop exits at line 63 (sub.w at cycle 84, read at start 68); the `$2A5A` loop exits at line 34 with the sub.w at cycle 96 (read start 80, D0=10).
- WST kept adding 160 bytes per line after the last display line (extrapolation in `setScanPosition` for non-rendered lines), so the counter at line 310 was `$04BB60` (247 lines): low byte `$60`, the wait loop polled with a 20-cycle period and left the restart 12-16 cycles later than Hatari.
- Fix: the display line passed to `setScanPosition` is clamped to `lastDeLine()+1`, so the counter holds its end-of-screen value (now `$049E00` exactly like Hatari). With lags 4 and 6 the `$2A5A` exit now reads at start 80 with D0=10 (Hatari: 80, 10); at lag 8 it was 84.
- NextST Full stays byte-identical to the reference at lags 4 and 6. ctest 14/14. SPOON still shows no overscan image at lags 4/6 (320x200 noise): at line 41 WST's per-line loop drifts from sync=0 @374 to @370 (Hatari stays at 376 for lines 39-60), a further 4-cycle slip in the demo's script between lines 40 and 41, not yet traced.

### LEA (d8,An,Xn) / (d8,PC,Xn) costs 14 cycles on the ST (rounded to 16): SPOON locks
- Line 40 -> 41 comparison with Hatari (breakpoints with `e LineCycles` on every instruction of `$2CB4..$2D4C`): all instructions cost the same except `lea ($0,A0,D1.w),A0` at `$2CE2`: Hatari 16, WST/Moira 12. Hatari's CPU generator documents it: "LEA in Ad8r and PC8r mode takes 12 cycles, but on ST it takes 14 cycles because of an unaligned memory prefetch in this EA mode".
- Fix: `executeInstructions` adds 2 wait cycles to LEA with (d8,An,Xn) or (d8,PC,Xn) sources (outside the ASE bus mode); the generic rounding to 4 makes it 16. This was the 4-cycle slip WST showed from line 41 on (sync=0 write at 370 instead of 374).
- Result: SPOON's per-line sync=0 write is now 342 (lines 36-38) and 374 (lines 39-60), the same sequence as Hatari (344/376) with the constant 2-cycle stamp offset. SPOON renders the full 416x274 bubble background with the logo and no noisy strips with the default counter lag (4) and with lag 6; NextST Full stays byte-identical; ctest 14/14.

### SPOON: WST vs a Hatari capture (window grab of Hatari running SPOON, 416x274 borders mode)
- Same picture in both: bubble background over 416x274 with both side borders open, logo "MEGADEMO CALLED ..." at the same place (x 140..270, y ~60..80).
- Remaining difference: the narrow strip at the right edge (data past the picture, as the user also saw in Hatari): Hatari's strip starts at pixel 396 (about 16 px wide, then 4 px black); WST's is about 4 px wide at the very edge.
- Tried and reverted: Hatari's DE end for a right border opened by a 60 Hz write at 376 is `512 + HSync_On_Offset_Low` (460 on STE, 462 on STF) while WST uses 464. Using 460 in WST shears the whole picture (noise) because WST derives the bytes fetched per line from the DE window ((stop-start)/2); Hatari's byte count per line is fixed (26+160+44 = 230) and independent of DE_end. Not applied.
- Hatari screen grab method (no key injection needed): launch Hatari with SPOON, wait, bring its window to the front and copy its client rectangle with DPI awareness (`run\shot2.ps1` in the Hatari working folder).

### Timer B follows Hatari's DE end; bytes per line stay on the fetch stop
- Hatari positions Timer B at `DE_end + TIMERB_VIDEO_CYCLE_OFFSET` (`Video_TimerB_GetPosFromDE`); for a right border opened by a 60 Hz write at 376, `DE_end = 512 + HSync_On_Offset_Low` = 460 (STE) / 462 (STF), while the bytes per line are fixed (26+160+44=230).
- WST: `timerBAt_` now uses 460/462 instead of the 464 fetch stop for those lines; `lineDeStop_` (464) still drives the bytes fetched, `rightOpenPending_` and rendering. NextST Full byte-identical; SPOON changes slightly (raster timing), ctest 14/14.
- The narrow strip at SPOON's right edge is unaffected by this: Hatari's starts 16 px earlier (about byte 200 of the 228-byte window, bubble data ends there) than WST's (about byte 208). Cause not found yet; the canvas window/start of the visible area vs. the per-line data origin is the next place to compare.

## Hard-disk images: IDE port (Falcon layout) — first step of the capability plan

Consulted: esp32ste `falcon_ide.c` (task-file layout, command set, bus order) and Hatari's IDE map (data `$F00000/2`, registers `$F00005..$F0001D` every 4 bytes, alternate status `$F00039`); reimplemented, not copied.

- `hd_image.{h,cpp}`: raw image file (512-byte sectors, 64-bit seeks, read-only fallback), shared by the future ACSI front end.
- `atari_ide.{h,cpp}`: two ATA drives, IDENTIFY, READ/WRITE SECTORS and MULTIPLE, VERIFY, SEEK, INIT PARAMS, SET MULTIPLE, SET FEATURES, power commands, CHS (geometry = largest heads×sectors ≤ 16×63 dividing the image) and LBA, soft reset, interrupt line. One scan line (512 cycles) per sector step. INTRQ is ORed into GPIP 5 with the floppy/DMA interrupt.
- The port exists only while an image is attached (otherwise the old bus-error/open-bus behaviour is unchanged on every model). It is machine-independent: the ST/STE/Mega STE also see it, so EmuTOS (and HDDRIVER's IDE module) can use it. Worker: `--ide0/--ide1 <image> [--ide-ro]`; `wst_frame_dump`: `WST_IDE0/WST_IDE1` (always read-only).
- Verified: new test `wst_phase_q` (IDENTIFY, LBA and CHS reads, out-of-range error, abort, write landing in the file, read-only refusal); ctest 15/15. EmuTOS 1.4 on an STE with the user's 7 GB `JUAU2.img` (read-only, 13 671 875 sectors): the desktop shows drives C–O and the driver read 71 sectors.
- Not done yet: the data lanes' byte order against HDDRIVER (to be checked with HDDRIVER 13.02 from the user's `ATARI_DOWN`), ACSI front end, partition/boot-sector tooling, config/profile fields for images.

### HDDRIVER 13.02 on the IDE port (verified)

HDDRIVER's manual does not state the IDE address; tested empirically. Setup (scratch only, nothing of the user's modified): a throw-away IDE image = MBR (one FAT12 partition) + a floppy-format folder holding `AUTO\ETOS_FIX.PRG` (efix102) and `AUTO\HDDRIVER.PRG` (13.02); EmuTOS 1.4 US on an STE, 4 MB, `WST_IDE0=<image>`. At frame ~310 the screen shows "EmuTOS Hard Disk Driver Fix V1.02", then "HDDRIVER V13.02" with **"Atari IDE 0.0: WST IDE DISK IMAGE"** (our IDENTIFY string) and the other IDE/ACSI slots "[No device]": HDDRIVER finds the Falcon-layout IDE port on a plain STE and reads IDENTIFY correctly (byte order of the data register matches). ETOS_FIX reported "Partition C: is Windows compatible, ETOS_FIX not applied" (expected for that test partition; the fix is only needed for Atari-style partitions).
Not yet verified: HDDRIVER mounting the user's 7 GB image (its sector 0 carries a PPERA autoboot driver aimed at ACSI), writes through HDDRIVER, TOS 2.06/iTOS instead of EmuTOS.

## Hard-disk images: ACSI front end

Consulted: esp32ste `acsi.c` (HDC select through the DMA chip, first byte with A0 low, per-byte interrupt, status byte, REQUEST SENSE/INQUIRY/MODE SENSE/READ CAPACITY/READ/WRITE, ICD `$1F` extended form) and the ASE ACSI driver as architecture reference; reimplemented.

- `atari_acsi.{h,cpp}`: 8 devices on `HdImage` files; command bytes arrive through `$FF8604` when mode bit 3 (HDC) is set; every non-final byte raises the interrupt (GPIP 5) as "ready for the next byte"; the final one runs after ~1000 cycles + 2 per byte moved, then the status byte and interrupt. Data moves through the DMA chip's address/sector count (`AtariDmaFdc` implements `AcsiDma`: `toRam`/`fromRam`; the count runs down, data stops when it runs out). A target with no image does not answer. GPIP 5 now combines floppy INTRQ and ACSI.
- Worker: `--acsi0..7 <image>`, `--hd-ro` (also `--ide-ro`); `wst_frame_dump`: `WST_ACSI0..7` (read-only).
- Verified: new `wst_phase_r` (INQUIRY, READ(6) with DMA address/count, ICD READ CAPACITY, WRITE(6) landing in the file, out-of-range → CHECK CONDITION); ctest 16/16.
- **Real-world check**: the user's PPERA iTOS 2.16 ROM (`26UBOM17.IMW`, 256 KB, TOS 2.16, base `$E00030`, extracted to a scratch directory) boots on an STE (4 MB) from `JUAU2.img` (7 000 000 000 bytes, read-only) as ACSI 0: PPERA's autoboot driver in sector 0 runs, the partitions mount, and `GMMJ.PRG` (the game menu, 2 900 titles) is on screen after 312 sector reads.
- Not yet verified: launching games from that menu (needs scripted input), writes on the real image (all tests read-only), TT/Mega STE, HDDRIVER via ACSI, profile/config fields for images.

### First game launches from the PPERA menu (GMMJ) — status: WST crashes, Hatari not yet comparable

Tooling added to `wst_frame_dump` (diagnostic only): `WST_SCRIPT` (timed key/mouse/joystick/screenshot events), `WST_GEMTRACE` (GEMDOS/AES-shell call log, ring of last PCs at Pterm), `WST_RINGAT`, `WST_WATCHV`, `WST_SAVERAM`.
Findings on WST (iTOS 2.16 + `JUAU2.img` as ACSI 0, STE 4 MB):
- GMMJ boots to its list in WST and in Hatari alike (same ROM, same image; Hatari run with `--protect-hd on`).
- Selecting a game (joystick fire, or left-shift + click) makes GMMJ end with `Pterm(-1)` from the ROM's exception handler: the program takes a bus error at `$0222C4`: `move.b (A0)+,(A1)+` with A1 = 0 in user mode (destination copied from a GMMJ variable at `$227BC`, which is never non-zero in our run; just before it a string copy reads from address 0, so the same variable is used as a pointer to the selected game's path). No GEMDOS file operation happens between the click and the crash.
- Not yet known whether a real ST/Hatari sets that variable (unexplained difference in WST) or whether GMMJ needs another condition (e.g. its own selection step). The comparison with Hatari is pending: key injection into Hatari's window worked for the boot (no input needed) but letter keys mapped as a keyboard joystick did not move GMMJ's selection, and mouse injection into Hatari is not available; a different input route (Hatari `--parse` debugger writing memory / a real SDL event injection) is needed.

Update (user check): the user ran GMMJ in Hatari (same iTOS 2.16 ROM, same image, `--protect-hd on`) and selecting a game **fails there too**. So the GMMJ crash is not specific to WST; likely causes to separate: the iTOS ROM itself, a feature of the real ACSI2STM adapter that GMMJ expects, or the image's data not being usable as-is. Next: retry with the user's original TOS 1.62 ROM (path pending) and with EmuTOS in both emulators.

Update (original ROMs): the user's `D:\...\ATARI_DOWN\ROMS` holds original TOS 1.04/1.62/2.06/3.06/4.04/4.92 (UK, zipped; extracted to scratch only). With **TOS 1.62 UK** on an STE (4 MB) and `JUAU2.img` as ACSI 0 (read-only), GMMJ lists the games, a joystick-fire selection of "1943" loads PPERA's starter ("Press L for unlimited lives… Exit to Desktop: * on NumPad / Save gamestate: / on NumPad", the disk reads rising 310 → 630 sectors) and, after a key, the game's title picture (overscan 320×274, "1943 The Battle of Midway") runs from the hard-disk image. The same selection with PPERA's iTOS 2.16 ROM crashes in GMMJ (in Hatari as well), so the failure is that ROM's, not the emulated disk's. Not yet checked: TOS 2.06 UK, other games, Hatari side by side for this TOS.

### More games from the PPERA image (WST only; Hatari side-by-side not possible yet)

Same setup (STE 4 MB, `JUAU2.img` ACSI 0 read-only, GMMJ + joystick-fire launch, space after the loader screen):
- **TOS 1.62 UK**: "10th Frame" (title picture), "1st Division Manager" (title picture in overscan 320×274, then a black screen at the later check), "3D Galax" (cockpit with a black viewport) and "1943" (earlier) all load from the image (disk reads 1142–1632 sectors).
- **TOS 2.06 UK** (and PPERA's iTOS 2.16): GMMJ ends in the ROM's exception handler for every game tried (reads stay at 310): same failure in Hatari with iTOS 2.16 per the user's run, so it is GMMJ/2.x-ROM behaviour, not the ACSI emulation.
- Hatari comparison: input into Hatari's window from outside is unreliable here. An attempt with `SendKeys` went to the user's foreground window instead of Hatari (not repeated; the screenshot taken was deleted). A comparison needs Hatari's own control socket or the user driving it by hand.

Note (user): TOS 2.06 (and iTOS 2.16, which is built on it) is known to be incompatible with many ST/STE games, so the GMMJ failure under 2.x is expected and not an emulation bug to chase. Planned profiles: **games → TOS 1.62** (or 1.04/1.02 for older titles), **serious software (DTP/CAD/dev tools) → TOS 2.06 / iTOS 2.16 or EmuTOS + HDDRIVER**.

## Profiles: hard-disk images in `storage.hardDisks`

`Profile::hardDisks` (bus `acsi`|`ide`, unit, path, read-only by default, `"mode":"direct"` to write); JSON load/save, layer merge (a layer replaces the list), phase J test extended (round trip, defaults, unit clamp, bad entries dropped, replacement); worker applies the profile's list after the machine is built, and `--acsiN/--ideN/--hd-ro` flow through the same profile layer (command line wins). Docs: `docs/config.md` section and `docs/profiles/{games,work}.example.json`. Checked: `worker --profile games.json` (TOS 1.62 UK + `JUAU2.img` on ACSI 0, read-only) boots to the GMMJ list; ctest 16/16.
Not done: a UI to pick/save profiles, overlay (copy-on-write) mode for big images, boot-set selection (XBOOT-like).

## Hard-disk images: overlay (copy-on-write) mode

`HdImage::openOverlay`: base image opened read-only and never written; written sectors append `{lba, 512 bytes}` records to a side file (`WSTHDO1` header with the base size; records re-indexed at open, a torn last record dropped; an overlay made for a different image size is refused so two images are never mixed); reads prefer the side file; `discardOverlay()` resets. Profile `storage.hardDisks[].mode` = `overlay` (new default) | `readonly` | `direct`; worker side files under `<config>/overlays/<programKey(image)>-<bus><unit>.hdo`; CLI `--hd-ro`, `--hd-direct` (default overlay). Test: `wst_phase_q` extended (write via IDE lands in the side file, base bytes unchanged, persists across reopen, unwritten sectors from base, discard, size-mismatch refusal) and `wst_phase_j` (mode round trip); ctest 16/16.

## Audit: profile folders and Windows selector

- Reference: Hatari/ASE keep per-machine configuration files; neither has a per-profile folder, so the layout is WST's own.
- `config.{h,cpp}`: `profilesDir`, `listProfiles`, `loadNamedProfile` (name validated, relative paths resolved against the folder).
- `worker`: `--profile-name`; overlay side files go to the profile folder.
- `stexec`: native Win32 list (no emulator UI); marker stubs `ATARI.PRG`/`DESKTOP.PRG` (<= 64 bytes) trigger it.
- Test: `phase_j` covers listing, relative path resolution, invalid and missing names. ctest 16/16.
- Created `%APPDATA%\WST\profiles\Games` (TOS 1.62 UK copy + PPERA image on ACSI 0, overlay). `worker --profile-name Games` loads it, attaches the
  disk and boots TOS 1.62 to the desktop with drive C; identical to the equivalent `--profile` file. The selector dialog itself was built but not clicked through (no input injection into the user's session).

## Audit: first OS profiles
- Profile folders `Games` (TOS 1.62 UK) and `iTOS` (PPERA iTOS 2.16 ROM copy, same image on ACSI 0, overlay) exist under `%APPDATA%\WST\profiles`.
  `worker --profile-name iTOS` boots to the iTOS desktop with the hard disk icon. These are user data, not part of the repo.
- Double-click check with `wst_frame_dump` (TOS 1.62, clicks 4 frames apart on FLOPPY DISK): GEM opens the drive, so the IKBD/button path works.
  GEM drops a menu when the pointer passes the menu bar and the next click only closes it.
- Pending: MiNT, MagiC (ROM/RAM in `D:\ATARI\Software\TWISTER`), EmuTOS+HDDRIVER boot image.

## Audit: EmuTOS-HDDRIVER profile
- `%APPDATA%\WST\profiles\EmuTOS-HDDRIVER`: EmuTOS 1.4 UK 192K ROM copy + `hd.img` on IDE 0 (direct mode: it is the profile's own system disk).
  `hd.img` is the scratch image from the IDE audit (MBR + 720K FAT12 partition holding `AUTO\ETOS_FIX.PRG`, `AUTO\HDDRIVER.PRG`, `HDDRUTIL.APP`); tiny on purpose, repartition/grow it with HDDRUTIL or replace it.
- `worker --profile-name EmuTOS-HDDRIVER` boots to the EmuTOS desktop with disk C. The HDDRIVER banner was verified in the IDE audit with the same image; not re-checked in the worker.

## Audit: XBoot, FAT16 disk builder, named-profile isolation
- **Bug found:** the global `config.json` (`storage.drives` C: -> host folder) was merged into named profiles, so the GEMDOS bridge replaced the profile's own C: and
  skipped its AUTO folder (explains why `Games` showed the desktop instead of GMMJ, and why XBoot never ran). A named profile now starts with no drive folders unless it lists some.
  Verified: `Games` -> GMMJ list (310 ACSI reads), `EmuTOS-XBoot` -> XBoot screen.
- **EmuTOS ROM size:** the 192 KB EmuTOS has no IDE driver; the profiles that use IDE need the 256 KB image (`etos256us.img`). `EmuTOS-HDDRIVER` and the new `EmuTOS-XBoot` use it.
- **XBoot III** (`XBOOTPRG.zip` has only `XBOOT.PRG`; manual read from `XBoot III Manual Remaster.pdf`): runs from `\AUTO`, must be physically first there (it renames PRG<->PRX to select what loads),
  needs >= 640x200 (EmuTOS switches to medium). Verified in the worker: lists ETOS_FIX/HDDRIVER, "No sets loaded". Profile `EmuTOS-XBoot` (IDE 0, direct mode: XBoot rewrites names on its disk).
- **`wst_mkdisk <folder> <out.img> [sizeMb] [--first NAME] [--label L] [--ahdi]`** (`host_disk.{h,cpp}`): MBR + FAT16 image from a folder, optional first-in-directory order, tested in `phase_j`.
- **MagiC** (`MAGIXROM.IMG` 256 KB ROM; `Magic.zip` UK folder: `magic.ram`, `AUTO\magxboot.prg`, `GEMSYS`, `BIN`, `EXTRAS`):
  - ROM boot (as the TOS ROM) with the image on IDE or ACSI: "Offscreen driver not found / MCMD / system halted", only 1 sector read.
  - RAM version under EmuTOS 256K + IDE (493 reads, `magxboot.prg` + `magic.ram` load from the FAT16 image): MagiC starts, English texts, then the same "Offscreen-driver not found" halt. Not solved yet.
  - TOS 1.62 + ACSI with an AHDI root sector: nothing mounts (TOS 1.x needs a driver in the boot sector).

## Audit: CPU model and clock in the profile
- `machine.cpu` / `machine.cpuMHz` (+ `--cpu`, `--mhz`, `WST_CPU`/`WST_MHZ` in `wst_frame_dump`); `StMachine::setCpu/setCpuSpeed` (clock scaling with a carried fraction; peripherals stay on the 8 MHz clock). Config parsing, round trip, clamping and merge tested in `phase_j`.
- Verified with EmuTOS 1.4 256K: 68000 8/16 MHz, 68010 8, 68020 8/16 reach the desktop. 68030/68040 give a black screen: open item.
- MagiC check against Hatari (same ROM + images, ACSI/IDE, DOS MBR/AHDI): MAGIXROM.IMG, and magic.ram under EmuTOS 256K, stop with the same "Offscreen driver not found / MCMD / system halted" in Hatari 2.6.1 as in WST, so it is not a WST emulation difference (the installed file set or hardware assumptions are the likely cause).
- MagiC with `C:\MAGX.INF` (from EXTRAS, `#_DEV 3 0` and `#_DEV 2 0`: ST medium/low) on the FAT16 image under EmuTOS 256K + IDE: same "Offscreen-driver not found". MagiC asks for `C:\GEMSYS\*.NOD`, `C:\GEMSYS\*.OSD` and `C:\GEMSYS\GEMDESK\MCMD.TOS` through its own GEMDOS and no disk sector is read for them, so MagiC sees no C: drive. Cause still open.

## Audit: HDDRUTIL under EmuTOS (MagiC driver attempt)
- `wst_frame_dump` accepts `WST_HDW=1` (attach ACSI/IDE images writable; scratch images only).
- HDDRUTIL runs in WST: needs 640x200 (EmuTOS `Options > Change resolution` = Ctrl+R then Return), shows "A faulty mass storage driver is installed" (Proceed with Return; mouse clicks on that dialog did not register but keys do), then lists drive `C: WST IDE DISK IMAGE, 32.0 MiB`.
- `Install HDDRIVER...` stays disabled: HDDRIVER 13.02 sees the IDE device ("Atari IDE 0.0: WST IDE DISK IMAGE") but EmuTOS has already mounted the DOS-compatible partition and the drive in HDDRUTIL is EmuTOS's XHDI ("faulty"), "0 Devices" for HDDRIVER. So the driver cannot be installed from EmuTOS with a DOS MBR disk.
- Next to try: real TOS (1.62/2.06) booted with a floppy holding `AUTO\HDDRIVER.PRG` + `HDDRUTIL.APP`, so HDDRIVER owns the IDE disk and HDDRUTIL can write its driver to the boot sector.

## Audit: TOS 2.06 + HDDRIVER floppy setup profile
- TOS 2.06 UK needs ~4000 frames to finish its memory test at 4 MB (not a hang). With floppy A (`AUTO\HDDRIVER.PRG`, `HDDRUTIL.APP`) and the 32 MB FAT16 MagiC disk on IDE 0, HDDRIVER loads from the floppy and the desktop shows A: and a hard disk.
- TOS 2.06 `Options > Set Preferences > ST Medium` gives 640x200 (needed by HDDRUTIL).
- Driving this GUI with scripted clicks is unreliable (icon hit areas are a few pixels; button/icon clicks sometimes ignored), so the profile `TOS206-HDDRIVER-Setup` (user data) is left for a manual HDDRUTIL run: Install HDDRIVER on C:, then MagiC can be retried.

## Audit: ACSI command continuation (MagiC PPERA image boots)
- Symptom: `mag62wd.img` (PPERA ACSI loader in sector 0) read only sector 0 in WST, then jumped into zeroed RAM.
- Cause: the loader writes its second command byte with the DMA mode still `$88` (A0 low). `AtariAcsi::commandByte` treated every A0-low byte as a new command start, restarting the packet.
- Fix: an A0-low byte arriving mid-command (device selected, not busy, count < length) is a continuation. Added `WST_HDTRACE` ACSI command trace.
- Result: `MAG62UM_0206.IMG` (ROM header 0206) + `mag62wd.img` on ACSI0 reaches MAGXDESK (drives A, B, C, D, U) in frame_dump. Reference: Hatari behaviour (same image boots there); semantics only.

## Audit: monochrome monitor profile (`video.monitor`)
- Added `Profile::monitor`, `AtariMfp::setMonochrome` (GPIP7 low at reset) and `StMachine::setMonochrome`; the STE GPIP7 = mono XOR DMA-sound logic in `st_machine.cpp` now honours it (first attempt had no effect because that code overwrote the line). frame_dump: `WST_MONO=1`.
- Shifter high res output is now black/white only (pixel XOR palette-0 bit 0) instead of palette colours 0/1 (MagiC's palette showed red).
- Verified: TOS 1.62 mono -> 640x400 res=2; MagiC (PPERA 0206 + mag62wd.img) mono -> MAGXDESK 640x400. Profiles `MagiC` (color, medium observed) and `MagiC-Mono`.

## Audit: MagiC boot files and memory (frame_dump WST_MEMINFO)
- `mag62wd.img` C: holds MAGIC.RAM (246,232 B, a PRG-format kernel), MAGXBOOT.PRG, MAGX.INF (`log=C:\BOOT.LOG`), BOOT.LOG (0 bytes). WST run with a writable copy: 0 writes, BOOT.LOG stays empty (MagiC logs nothing here).
- Memory (4 MB): phystop=$400000, memtop=$3F8000, membot=$1C16E (~3.86 MiB free ST-RAM by the TOS variables). `ramtop` ($5A4)=0: no FastRam/TT-RAM. WST has no TT-RAM at all (capability-plan item).

## Audit: TT-RAM (machine.ttRamKb)
- `StMachine::setTtRam`, new `TtRam` address region at `$01000000`, 32-bit address mask only with a 68020+ and TT-RAM fitted; `$FFxxxxxx` folds to the 24-bit I/O page (a first run hung at `move.w #$100,$8606` sign-extended to `$FFFF8606`). Profile field `machine.ttRamKb`, worker message, `WST_TTRAM` in frame_dump; unit test in phase_j.
- The MagiC ROM (PPERA 0206) probes TT-RAM itself (writes at `$41FFFE`, `$141FFFC`...) and sets `$5A4=$01400000`, `$5A8=$1357BD13` with a 68030 (with the 68020 model its probe ends with ramtop 0); an emulator-side injection of those variables was therefore removed.
- With 68030 + TT-RAM MagiC's stack lives in TT-RAM (SP=$0100xxxx) but boot ends in "SYSTEM DESTROYED" (bus error bombs, no disk read). The same happens with a 68030 and no TT-RAM, so it is the 030 itself (probably the missing PMMU: line-F at $E04B36/$E0C886, then an illegal instruction at $E0CBDE), not TT-RAM. MagiC on 68000 and 68020 still boots (MAGXDESK).

## Audit: MagiC with 68020/68030 (TT-RAM and PMMU)
- CPU mapping changed: profile `68020` -> `M68020` (was EC020: 24-bit bus, so MagiC's ROM never found TT-RAM), `68030` -> `M68030` (Moira's 030 model with its MMU; was EC030).
- 68020 + 4 MB TT-RAM: the MagiC ROM now detects TT-RAM (`$5A4=$01400000`) and boots the PPERA ACSI driver (partitions C: 63 MB, D: 31 MB), then dies ("SYSTEM DESTROYED"): `jsr` through a vtable pointer `$00010001` of an object at `$19CD8`. The ACSI DMA writes (`DMA to $018B5C ... $019B5C`, 512 B each) land exactly on that memory: the driver's buffer is in TT-RAM (`$01018B5C`) and the ST DMA address (24 bits) drops the high byte. Without TT-RAM, MagiC boots fine (631 reads, MAGXDESK). Same failure with 1, 4, 8, 16 MB.
- 68030 (full model, no TT-RAM): boots to ~130 ACSI reads, then a bus error without an unmapped-address message (probably Moira's MMU translation) and "SYSTEM DESTROYED". Not investigated further yet.
- frame_dump: `WST_PEEK=<hex addr>` dumps 16 longs; `WST_HDTRACE` also prints `DMA to $addr`.

## Audit: MagiC 68030 vs Hatari (I/O page byte semantics)
- Reference: Hatari boots the same ROM (`MAG62UM_0206.IMG` + `mag62wd.img`, ACSI) with `--machine ste --cpulevel 3` (68030, MMU off): MAGXDESK. Hatari refuses the ROM in TT/Falcon mode ("This TOS version does not work in TT/Falcon mode"), so TT-RAM (TT/Falcon only in Hatari) cannot be tried there; Hatari's own ACSI DMA is ST-RAM only too (`STRam[nDmaAddr]`), as is WST's.
- HDDRIVER manual (1.1 Preferences): HDDRIVER and its cache can live in Fast-RAM (HDDRUTIL preference; useful for IDE) and "drivers booted into TT-RAM cannot be booted from the ACSI bus" - exactly the MagiC/ACSI/TT-RAM crash found earlier. IDE (PIO, no DMA) is the way to FastRAM.
- Model mapping back to `68030` -> EC030 (no MMU, like Hatari's default). With the full 68030 MMU MagiC builds page tables (CRP `$700`, TC `$80F04445`, 32 KB pages) in which `$E00000..` is unmapped for user-program fetches, so it faults (bus error, FC2 at `$E2349C`); not resolved (no reference to compare the table contents).
- Fix from Hatari's `IoMem_BusError*Access`: a word/long access in the I/O page raises a bus error only if every byte it touches is a bus-error address (a `move.w` at `$FFFA12` reads the MFP on the odd byte, the even byte reads `$FF`). `StMachine::read16/write16` now do that (MagiC's 030 hardware probe reads MFP with words; the 68000 path was equally wrong). Result: the 68030 run goes further (no fatal bus error at `$FFFA14`) but now spins at `$E065C4` (floppy/PSG select code) before any ACSI read; still open.
- frame_dump: `WST_BUSERR=1` (bus-error frame fault address/SSW), `WST_MMUPEEK=<hex>` (MMU registers and translation).

## Audit: FastRAM variables for ST TOS + profile TOS206-HDDRIVER-FastRAM
- TOS 2.06 clears `$5A4` during its init (last write at VBL 94), so HDDRUTIL/HDDRIVER could not see TT-RAM. With a 32-bit CPU and TT-RAM fitted, the machine now publishes `$5A4 = $01000000 + size` and `$5A8 = $1357BD13` once, at VBL 150 (what an accelerator's boot code does). Verified with TOS 2.06 + 68020 + 4 MB TT-RAM: `ramtop(5A4)=01400000`. Not run through ctest after this change.
- Profile `TOS206-HDDRIVER-FastRAM`: TOS 2.06, 4 MB ST-RAM, 68020, 4 MB TT-RAM, floppy A `hddriver.st` (overlay), IDE0 32 MB FAT16 `hd.img` (MagiC UK files; direct).

## Audit: worker double-click report
- User confirms double-click does not work in the real worker window (File > Open works). The core path was verified earlier with frame_dump (clicks 4 frames apart), so the SDL/worker side is the suspect. Added `WST_MOUSELOG=1` to the worker: every mouse button event is logged to `%TEMP%\wst_mouse.log` (SDL ticks, emulated VBL, DOWN/UP, SDL click count, position) to see the real timing of a double-click. Not yet analysed.
- TOS206-HDDRIVER-FastRAM / -Setup with `--cpu 68020`: TOS 2.06 boots (HDDRIVER.PRG runs from AUTO in both 68000 and 68020, same GEMDOS trace up to the desktop), but the desktop then shows "This system can not create or access a folder this far down the directory tree" with A: selected, which the 68000 run did not (it autostarted HDDRUTIL). Open.

## Audit: 32-bit bus must not decode the upper half of the address space
- With 68020 + TT-RAM, TOS 2.06 with HDDRIVER (worker profile TOS206-HDDRIVER-FastRAM) stalled on "Memory Test Aborted": a pointer `$80000472` (high-bit flag on an ST address) hit the 32-bit decoder as unmapped, ended in a jump to `$02E010E0` and a bus-error loop. `maskAddr` now folds every address >= `$80000000` onto the 24-bit space (TT-RAM keeps `$01000000..$7FFFFFFF` as a window sized by `ttRamKb`; other addresses below `$80000000` still bus-error, which MagiC's TT-RAM probe needs). Result: the profile boots to the TOS 2.06 desktop with HARD DISK (C) in the worker.

## Audit: HDDRUTIL-partitioned disk refilled with MagiC files
- HDDRUTIL (TOS/Windows partitioning, HDDRIVER selected as `A:\AUTO\HDDRIVER.PRG`, Fast-RAM on) rewrote the profile disk `hd.img`: MBR entry type 06 at LBA 32 (FAT16, 512 B sectors, 4 sectors/cluster, 3 reserved, 2x64-sector FATs, 512 root entries) plus an AHDI `BGM` entry at LBA 33, and installed `HDDRIVER.SYS` (24,084 B) on C:. Install was only enabled after the partition was created.
- The 226 MagiC UK files were lost; `scratchpad/tools/fat16inject.pl <img> <partition LBA> <folder>` (new, FAT16 writer with subfolders and `.`/`..`) copied them back at LBA 32. Verified: `MAGIC.RAM` and `HDDRIVER.SYS` read back byte-identical. Backup of the disk as HDDRUTIL left it: `scratchpad/hd_after_hddrutil.img`.

## Audit: MagiC from IDE with HDDRIVER, 68020 and TT-RAM
- `wst_frame_dump` with `MAG62UM_0206.IMG`, 68020, 4 MB TT-RAM and the HDDRUTIL-prepared IDE disk (HDDRIVER.SYS + MagiC files): 376 IDE reads, `$5A4=$01400000`, MAGXDESK with drives A, B, C, U (frame 2500). IDE has no DMA, so the TT-RAM buffers that broke ACSI are fine. Profile `MagiC-IDE-FastRAM` (overlay). Whether HDDRIVER/MagiC really placed code in Fast-RAM is not yet checked.

## Audit: MagiC memory use with and without TT-RAM (WST_RAMMAP)
- `wst_frame_dump WST_RAMMAP=1` prints the share of non-zero longs per 256 KB block. MagiC-IDE-FastRAM at frame 2500: without TT-RAM the first two ST-RAM blocks are 29% and 26% full; with 4 MB TT-RAM the first ST block is 2% and the first TT-RAM block 53% (rest empty): MagiC puts its heap/kernel structures in FastRAM and leaves ST-RAM (video, DMA buffers) free. The top ST block (11%) is the screen. Worker mouse log (single clicks only) shows ~50 VBL/s and clean DOWN/UP pairs; double-click reported fine in MagiC.

## Audit: profile MagiC-Mono-IDE-FastRAM
- Same as MagiC-IDE-FastRAM (MagiC ROM 0206, 68020, 4 MB TT-RAM, IDE0 `hd.img` overlay) with `video.monitor: mono`. frame_dump (`WST_MONO=1`): 640x400 res=2, MAGXDESK, `$5A4=$01400000`, 346 IDE reads, first TT-RAM block 48% full, first ST-RAM block 2%.

## Audit: original MAG62UM.IMG (header 0620) for the IDE profiles
- `C:\Users\a_vet\Downloads\MAG62UM\MAG62UM.IMG` (page atari.8bitchip.info/magic62.html, MagiC 6.2 with Mega STE support) is byte-identical to the PPERA ROM used so far (md5 4a9fa9f3...); only the header patch (`0620` -> `0206`, needed for a 68000 on Hatari/ACSI) differed. With a 68020 the unpatched ROM boots from IDE+HDDRIVER exactly like the patched one (376 reads, MAGXDESK, `$5A4=$01400000`), so profiles MagiC-IDE-FastRAM and MagiC-Mono-IDE-FastRAM now carry the original file (no patch). The ACSI profiles (MagiC, MagiC-Mono, 68000) keep the 0206 copy.

## Audit: CPU clocks with MagiC (68020 + TT-RAM, IDE profile)
- `WST_MHZ` 8/16/24/32/64/128 with `MAG62UM.IMG` + HDDRIVER IDE disk: all reach MAGXDESK with the same 376 IDE reads at frame 2500. Host cost for 2500 frames of the idle desktop (ARM64): 8 MHz 6.7 s (372 fps), 16 MHz 10.3 s (244), 32 MHz 16.8 s (149), 64 MHz 29.4 s (85), 128 MHz 53.9 s (46). Real time is 50 fps, so ~100 MHz is the practical ceiling for light desktop work and heavy code will hit it earlier; `machine.cpuMHz` accepts any integer 8..128 (e.g. 16 Mega STE, 25/33 TT-class 030 boards, 50). Only the CPU is scaled; video and I/O timing stay at 8 MHz.
- Profile `MagiC-IDE-FastRAM` now has `cpuMHz: 16` (Mega STE clock).

## Audit: 24 MHz in the real worker; 68020 desktop dialog not reproducible
- `worker --profile-name MagiC-IDE-FastRAM --frames 1500` takes 30.5 s at 16 MHz and 30.4 s at 24 MHz (real time is 30.0 s): both hold 50 fps.
- The desktop dialog "This system can not create or access a folder this far down the directory tree" (TOS 2.06 + 68020, seen before commit 715803c) did not appear again with the current build: Setup profile with `--cpu 68010`, `--cpu 68000 --mhz 16`, `--cpu 68020`, and the FastRAM profile twice (HDDRIVER banner: IDE 0.0 WST IDE DISK IMAGE, Drives: C, used memory 39 KiB) all reach a clean desktop/banner. Most likely fixed by the I/O-page byte-access change (be2f642) or the high-address fold (715803c); not bisected.

## Audit: MagiC on the 68030 (data cache vs I/O registers)
- Root cause of the 68030 hang: Moira emulates the 68030 data cache, which cached the MFP registers. TOS's floppy code waits for `TCDR` ($FFFA23) to change; the cached byte never did (the log showed longword-aligned reads `$FFFA20`/`$FFFA22` = cache line fills), so MagiC spun at `$E065C0` before any disk read. Hatari's STE 030 runs the same ROM because WinUAE's cache model keeps I/O uncacheable.
- Fix: `StMachine::ciin()` (Moira's CIIN input) inhibits caching for physical addresses >= `$F00000` (IDE `$F00000`, cartridge, I/O page). ROM and RAM stay cacheable.
- Result: `MAG62UM.IMG` + HDDRIVER IDE disk + 68030 (EC030 model, no MMU) boots to MAGXDESK with and without 4 MB TT-RAM (376 IDE reads at frame 2500, `$5A4=$01400000`, MagiC data in TT-RAM as with the 68020). The full 68030 with MMU (MagiC builds page tables that leave the ROM unmapped for user fetches) is still not used.
- Caveat: DMA (ACSI/FDC) writes RAM behind the cache; MagiC/TOS flush the caches around their own drivers, as on real accelerators.
- Profile `MagiC-030-IDE-FastRAM`: 68030 at 32 MHz, 4 MB TT-RAM, IDE `hd.img` (overlay), original `MAG62UM.IMG`.

## Audit: 68030 with PMMU (frame_dump only)

- `WST_CPU=68030mmu` in `wst_frame_dump` selects the full Moira `M68030` (PMMU on). Profiles keep `68030` = EC030 (no MMU), like Hatari's default.
- Hatari (STE, `--cpulevel 3 --mmu on`, 4 MB) boots MAG62UM to MAGXDESK. WST with Moira M68030 does not: MagiC enables the PMMU (TC=80F04445) and then takes a bus error at PC=E1112E (fault $35CA4 without TT-RAM, $E2349C with it); the level-C page descriptor is zero. Open: why Moira's walk differs from Hatari's (24-bit folding of logical addresses, TT0/TT1 matching).

### Correction (PMMU audit)

Re-running `WST_CPU=68030mmu` with MagiC-IDE-FastRAM (2500 frames, TT-RAM 0 and 4096 KB) reaches MAGXDESK and idles with TC=0: MagiC never enables the PMMU on this STE-class machine, exactly as in Hatari. The earlier "bus error at E1112E / TC=80F04445" reading came from a stale run and from printing the 68020 format-A frame layout on a 68030 format-B frame (the `WST_BUSERR` fault-address field is only valid for the 68020 frame). Nothing in the Moira table walk differs from Hatari for this boot. Protected-mode use (MiNT, MagiC on TT/Falcon) is untested.

## Audit: `machine.cpu: "68030mmu"`

Profiles/CLI accept `68030mmu` (full Moira M68030 with PMMU); `68030` stays the EC030. Profile `MagiC-030MMU-IDE-FastRAM` added (32 MHz, 4 MB TT-RAM). MagiC boots with it and leaves the PMMU off (see the correction above).

## Audit: TT030 groundwork (TOS 3.06)

- `StMachine::isTt_` is set by `loadRom` for a 512 KB ROM whose header version is 3.xx. The TT I/O windows (SCU `$FF8E00-0F`, SCSI DMA/NCR `$FF8700-8F`, SCC `$FF8C00-8F`, NVRAM `$FF8960-63`, TT mode `$FF8262` and palette `$FF8400-5FF`) are plain storage (`GenericPorts`) until each gets a model; SCU GPR1 resets to 1 (Hatari `scu_vme.c`). A second `AtariMfp` (`mfp2_`, base `$FFFA81`) answers the timer-poll loop at `$E0163A`.
- TOS 3.06 needs a full 68030 (`68030mmu`: it executes PMMU `f039` ops) and an FPU (`FRESTORE` at `$E00080`): `WST_FPU=1` in `wst_frame_dump` attaches a 68882 (`setCPModel`).
- Result: the ROM gets past hardware probing and the TT-RAM test, timer C ticks, and the Atari logo is drawn; then it keeps spinning in BIOS console calls, and the display stays the ST low-res logo because the TT shifter (`$FF8262`, 256-colour palette, TT video modes) has no model. Next: TT shifter, SCU interrupt gating, NVRAM/RTC, then see where the BIOS loop waits.
- ctest 16/16 passed. Hatari in `--machine tt` with this ROM showed only a black window in my 30 s test (not investigated).

## Audit: TOS 3.06 reaches GEM (NVRAM, TT-MFP interrupts, table walk as supervisor)

- Reference: esp32ste's TT (`tt.c`, `tt_mfp.c`, `tt_rtc.c`, CLAUDE.md "The TT"). ASE does not emulate the TT (not found in our references); Hatari does (`ioMemTabTT.c`, `scu_vme.c`, `falcon/nvram.c`).
- `AtariNvram` (`atari_nvram.h`): MC146818 at `$FF8961/63`, Hatari's default image with checksum, binary 24 h mode, VRT set, host clock; no alarm/periodic interrupts yet.
- The TT-MFP shares IPL 6 with the ST MFP (IPL calc and vector acknowledge), its GPIP inputs idle high (esp32ste).
- Root cause of the hang after the TT-RAM test (frame ~4366): TOS 3.06 builds its PMMU tables at `$700`; a table walk started by a user-mode access read them through the bus while `rd8` treated `$8-$7FF` as supervisor-only, so the descriptor read bus-faulted and the RTE to user code double-faulted (the same thing esp32ste documents: "a 68030 walks its tables as supervisor data"). Fix: `MMU030::walking` (set by Moira's `translate()` around the walk) lifts the check.
- Result: TOS 3.06 runs on into GEM (traps 1/2/13, AES) but the display is still the ST low-res frame: the TT shifter (`$FF8262`, 256-colour palette, TT modes) is next. ctest 16/16.

## Audit: TT shifter (TT medium, TT low, TT high)

- `StMachine::renderTtFrame()` (called after the ST shifter's `endFrame()` when `isTt_`): `$FF8262` bits 10-8 select the mode (4 = TT medium 640x480x4, 7 = TT low 320x480x8, 6 = TT high 1280x960x1), bits 3-0 the palette bank; the 256-entry palette at `$FF8400` is `$0RGB`; modes 0-2 keep the ST/STE path. Writes to the ST palette window `$FF8240` also update `palette[bank*16+i]` (STE bit order to TT, esp32ste `tt.c`). `$FF8262/63` had been swallowed by the ST shifter's window (`$FF8200-$FF8265`); they now belong to the TT registers.
- `Framebuffer::stride`: TT pictures have their own size and stride; the worker texture is 1280x960 and `SDL_UpdateTexture` takes the picture's rect and pitch; `frame_dump` writes the PNG with the frame's stride.
- TOS 3.06 ROM now attaches a 68882 itself (`loadRom`), and the worker defaults a TT ROM to `68030mmu` at 32 MHz. Profile `TOS306-TT` (TOS 3.06, 68030mmu, 32 MHz, 4 MB ST-RAM + 4 MB TT-RAM).
- Checked: memory-test screen in TT medium (640x480) and, via Options > Set Preferences > TT Medium > OK, the desktop at 640x480 (frame_dump `WST_SCRIPT`). TT low and TT high are covered by a unit test (`testTtVideo`) only. The timing stays the ST's (50 Hz, 313 lines): the TT's 60 Hz / 521-line frame is not modelled. ctest 16/16.

## Audit: ACSI on the TT; `machine.cpuCaches`

- TOS 3.06 mounts an ACSI disk like TOS 2.06 does: `mag62wd.img` gives drive C: (`_drvbits` = $0F) and the same reads. `h_ahdi.img` was never recognised by TOS 2.06 either (not a TOS problem). No SCSI is needed to boot from a disk.
- Crash seen in the worker with `TOS306-TT-ACSI` (4 bombs = illegal instruction at `$26814`): the PPERA loader clears its BSS and jumps (`jmp $27392.l` at `$267FC`), but the 68030 instruction cache served the stale words of an older code, so the CPU ran into the middle of the instruction. It depends on timing: 8 and 16 MHz boot, 24 and 32 MHz crash; with the emulated caches off (`WST_NOCACHE=1` in frame_dump) it boots at 32 MHz. Hatari does not emulate the 68030 caches by default, either. DMA writes now invalidate the CPU cache lines (`AtariDmaFdc::setDmaWriteHook`), which is right but was not the cause here.
- New `machine.cpuCaches` (bool, default true; false switches both caches off). Test in `phase_j_tests`; documented in `docs/config.md`. The profiles `TOS306-TT` and `TOS306-TT-ACSI` need `"cpuCaches": false` in their `machine` section (not applied by me: the edit of those profile files was blocked).

## Audit: double click on TOS 2.06 / 3.06

- With `frame_dump` scripted clicks (press 4 frames, release, press): a release-to-press gap of up to 6 frames (120 ms; ~200 ms press to press) opens the drive window, 7 or more does not, on TOS 2.06 at 8 MHz and TOS 3.06 at 32 MHz alike: the AES default double-click speed, not an emulation fault (MagiC's own window is wider, which is why it worked there).
- `input.doubleClickAssist` (default on): on SDL `clicks == 2` with the first press older than 150 ms, the worker queues press, release (2 frames apart) before the real press. Not tested with a real mouse in this session (no way to inject host input): needs the user's check.

## Audit: IDE on the TT (NCR 5380 without targets)

- TOS 3.06 + HDDRIVER 13.02 (floppy `hddriver.st`) + IDE disk: HDDRIVER finds `IDE 0.0` then scans the SCSI bus; with the NCR 5380 as plain storage it waited for arbitration (ICR bit 6, AIP) for a long time per ID. `AtariNcr5380` (`atari_ncr5380.h`, registers as esp32ste's `tt_scsi.c`): odd bytes only (even read $FF), bus status shows the initiator's own RST/BSY/SEL, bus-and-status has phase match, AIP follows the mode's arbitrate bit; no targets, so every selection times out at once.
- Result: `_drvbits` = $07, drive C: on the desktop (4 IDE reads), at 32 MHz with the CPU caches on and off; same in the worker with profile `TOS306-TT-IDE` (TOS 3.06, 68030mmu, 32 MHz, 4 MB TT-RAM, HDDRIVER floppy and `hd.img` of `TOS206-HDDRIVER-FastRAM` as overlays). ctest 16/16. `WST_TTTRACE=1` traces NCR accesses.

## Audit: CPU caches as timing only

- `Cache::timingOnly` (Moira, set by `StMachine::setCpu`): tags and hit/miss behaviour (the cycle discounts) stay, but a hit returns the longword currently in memory (`Cache::fresh`: physical address by `mmu.peek` when the PMMU is on; falls back to the cached copy on a fault). Same idea as esp32ste's tags-only caches ("data always from memory, so DMA can't leave them stale"); the real 68030 does serve stale lines after DMA or stores to cached code, TOS flushes where it must.
- Result: `mag62wd.img` on ACSI boots to the desktop on TOS 3.06 at 24 and 32 MHz with the CPU caches **on** (they crashed with 4 bombs before); MagiC on the 68030 + IDE profile unchanged (376 reads, MAGXDESK); ctest 16/16. `machine.cpuCaches: false` stays as an off switch; profile `TOS306-TT-ACSI` no longer needs it.

### TT backlog (open items)
- 60 Hz TT video timing (in progress).
- Verify TT low and TT high desktops (only unit-tested so far).
- **Model MFP2 and the SCU fully**: MFP2 is a plain second AtariMfp (no TT-specific GPIP wiring: SCSI/DMA/RTC lines), and the SCU (`$FF8E00-0F`) is storage only, with no interrupt gating or VME/SCU masks and no VME bus interrupt routing.
- DMA sound on the TT (same STE hardware): check the end-of-buffer interrupt path through MFP1/MFP2/SCU and TT-specific sound programs; buffers must be in ST-RAM.
- SCSI targets + DMA on the NCR5380, SCC, RTC alarm/periodic IRQ, MiNT profile.

## Audit: TT 60 Hz video timing

- Reference: esp32ste CLAUDE.md "The TT": colour monitor modes run at ~59.9 Hz (521 lines x 257 bus cycles); ST low/medium show 200 lines doubled.
- WST: when `isTt_`, a frame is `kTtLinesPerFrame` = 261 lines x 512 cycles = 133632 cycles (59.86 Hz at 8 MHz); the 200 display lines are 34..233 (`firstDeLine()/lastDeLine()`), the video counter restarts 3 lines before the frame end. ST/STE timing is untouched (50 Hz, 313 lines).
- Verified: TOS 3.06 (68030mmu, FPU, 4 MB TT-RAM, 32 MHz) reaches the GEM desktop in frame_dump; ctest 16/16.
- Not done: the TT's 480/960-line shown windows with their exact line counts (521 x 257 cycles, TT high 71 Hz 1000 x 113): the cycle total matches but the per-line structure is the ST one, so raster effects in TT modes are approximate. TT high keeps 60 Hz.

## Audit: TT low desktop verified, TT high not reachable

- TOS 3.06 + frame_dump scripted mouse (Options > Set Preferences > TT Low > OK, with the 60 Hz timing): the desktop comes up at 320x480 in 8 bitplanes with the right palette (green background, icons, menu bar). Dialog clicks need the cursor to settle ~8 frames before the press.
- TT high: TOS greys the "TT High" button because it is offered only with a monochrome TT monitor (it decides from the monitor-sense lines). WST has no TT mono monitor option yet, so the 1280x960 desktop is still only covered by the unit test. Next: a `video.monitor` mono sense for the TT (esp32ste/Hatari reference) and TT high at 71 Hz.

## Audit: TT mono monitor (TT high desktop)

- Reference: esp32ste `tt.c` (`monitor_follows`: the MFP1 GPIP 7 mono-detect line low = TT High) and TOS 3.06 offering "TT High" only with it. WST reuses `video.monitor: "mono"` (`setMonochrome`): with TOS 3.06 the machine boots straight into TT high, 1280x960 desktop (frame_dump `WST_MONO=1`). Profile `TOS306-TT-Mono` added.
- Worker: 1280-wide frames use linear filtering (nearest at the usual non-integer window scale made the 1-pixel dither and the 8x16 font illegible, user report); other modes stay nearest.
- Not done: TT high at 71 Hz (it runs at the 60 Hz TT timing), switching between mono and colour modes at runtime.
- Worker display (TT high on a 2880x1800 / 200% laptop, user check): the process is now per-monitor DPI aware (`SDL_HINT_WINDOWS_DPI_AWARENESS=permonitorv2`), so window sizes are physical pixels and 1280x960 shows 1:1 without Windows bitmap scaling; the initial window size is multiplied by the display DPI factor so other modes keep their size. A 1280-wide frame resizes a smaller window to 1280x960 capped to the usable desktop (4:3) and centres it. User: "se ve perfecto".

## Audit: TT high at 71 Hz

- esp32ste: TT high is 1000 lines x 113 bus cycles (70.8 Hz). WST renders the TT pictures at frame end, so only the frame length matters: `StMachine::linesPerFrame()` returns 221 lines x 512 cycles (113152 cycles, 70.7 Hz) when `$FF8262` selects TT high, 261 for the other TT modes, 313 on ST/STE. The per-line structure (HBL/Timer B) stays the ST one.
- Verified: TOS 3.06 mono desktop unchanged in frame_dump; ctest 16/16.

## Audit: TT SCU interrupt masking, MFP2

- References: Hatari `scu_vme.c` (SCU system mask `$FF8E01`, state `$FF8E03`, interrupter `$FF8E05`, VME mask `$FF8E0D`, state `$FF8E0F`; reset values 0, TOS sets `$14` and `$60`), esp32ste `tt_mfp.c` (the TT-MFP is the ST MFP's code again, GPIP inputs idle high, shares level 6) and `tt_vme.c` (only the VME mask is used, for the LANCE card).
- WST `updateIpl()` on a TT: MFP/TT-MFP (level 6) needs VME mask bit 6, VBL (4) system mask bit 4, HBL (2) bit 2, software interrupt (level 1: `$FF8E05` bit 0 with mask bit 1). `$FF8E03` / `$FF8E0F` read the pending state through the masks; writes to `$FF8E00-0F` re-evaluate the IPL. ST/STE/Mega STE paths are unchanged.
- Verified: TOS 3.06 desktop in frame_dump; ctest 16/16.
- Not modelled: the SCC (level 5, no SCC yet), VME level 3 interrupter, SCU "accessing a mask clears the pending state" (the VBL/HBL are latched by the glue until acknowledged), VME card space `$FE000000` (bus errors elsewhere as on a TT without cards), TT-MFP GPIP wiring (SCSI/RTC lines: its inputs idle high, as esp32ste).

## Audit: DMA sound on the TT

- The TT has the STE's DMA sound (same registers `$FF8900-$FF8925`, Microwire, 6.25/12.5/25/50 kHz, end-of-frame through MFP1 GPIP 7 / Timer A); the Falcon's codec is different and out of scope. WST's `AtariSteAudio` is attached whenever `isSte_`, which a TT sets, and fetches from ST-RAM only (`ram_`), like the real chip: a buffer in TT-RAM plays nothing.
- With the SCU model the end-of-frame interrupt reaches the CPU through MFP1 (level 6), gated by VME mask bit 6 (TOS sets it).
- Not verified: no TT-specific sound program was run (only code review of the shared path); the existing STE audio tests do not run on a TT machine.

## Audit: st_mint-1.5 (FreeMiNT 1.19 + XaAES + TeraDesk) on an emulated ST

- Image: `st_mint-1.5.img` (subsole.org, 512 MB ACSI disk, AHDI 5 driver, 4 MB RAM minimum, ST high). Profile `StMint-Mono`: TOS 2.06 UK, STE, 4 MB, mono monitor, the image as ACSI unit 0 in overlay mode (the extracted copy lives in the scratchpad, the downloaded zip is never touched).
- Result: boots through the TOS/MiNT log (FAT32 driver, keyboard table, XaAES) to the TeraDesk desktop in about 6000 frames (~28 s in turbo); worker and `wst_frame_dump` (`WST_ACSI0`, `WST_HDW` on the scratch copy) agree (reads 3805, writes 96). `Unmapped` / bus error messages in the log are MiNT probing TT/Falcon hardware, as on a real ST.
- One early run stopped at an empty XaAES (black desktop, scheduler loop at `$4E50x`, reads 2517, writes 120); a stale overlay then kept it there. Four later runs with a fresh overlay all reached the desktop (reads 3797-3805). Not reproduced, cause unknown (candidate: host-clock dependence); if it recurs, delete the profile's overlay first and log the host time.
- **Cause of the real-time hang found**: the IKBD clock (`0x1C`) answered with the host clock. Run in real time (non-turbo) FreeMiNT/XaAES stopped at an empty XaAES (reads 2501); with a fixed clock (`WST_CLOCK`) or in turbo it did not (reads 3805). The clock now runs on emulated time (50 frames = 1 s, `AtariIkbd::tickFrame()` from the VBL) starting at the host time (or `WST_CLOCK="YYYY-MM-DD hh:mm:ss"` for diagnostics), and `0x1B` (set clock) is honoured. Verified: worker in real time and frame_dump both reach TeraDesk (reads 3805, writes 96); the exact reason why a host-driven clock confuses MiNT was not traced. ctest 16/16.

## IKBD mouse motion coalescing (clicks lost behind a packet backlog)

Report: under FreeMiNT/XaAES clicks were sometimes hard to register and double clicks needed several tries.
Cause found by reading the path: every host motion event became a 3-byte relative packet in an unbounded queue
that drains at the real serial rate (7812 baud, ~260 packets/s). A fast host mouse (or the pointer-tracking
corrections) builds a backlog, and the button packet waits behind it; a press+release arriving close together
then reaches the ST late and squeezed. The real IKBD sums motion between serial packets.
Fix (`AtariIkbd`): while the output queue is busy, relative motion is accumulated (`pendDx_/pendDy_`) and sent as
one packet when the queue drains (`pop()`); a button change flushes the pending motion first, so ordering is kept.
Not verified by the user yet; ST/STE keyboard and joystick paths are unchanged.

## IDE: raw-drive (byte-swapped) images

`card.img` (FreeMiNT distro for TT/Falcon) stores each sector in raw ATA order: every byte pair is swapped relative
to the Atari big-endian view (its root sector shows `04 60 00 60` for a `60 04` BRA). Swapped back it is a normal AHDI
root sector: two 500 MB `BGM` (FAT) partitions and a ~2.9 GB `LNX` (ext2) one. Hatari handles this with its IDE
byte-swap setting (auto-detect from the partition table, `ide.c` `byteswap`).
`AtariIde::attach` now reads sector 0 and compares a plausibility score (AHDI entries with the exist flag and
alphanumeric ids, or the 55AA mark) as stored and with each pair swapped; if the swapped reading scores higher the
drive swaps the bytes of every data sector it reads or writes (identify data is unaffected). Images in plain order
(e.g. `mag62wd.img`) score the same as before and keep working unchanged.

## TT: boot of card.img (FreeMiNT) — ACSI byte swap + full SCC

`card.img` (FreeMiNT distro, raw-drive byte order) boots on the TT through ACSI: TOS 3.06 only scans ACSI/SCSI for a
boot sector (IDE is Falcon-only), and the image's HDDRIVER boot code then loads the driver. `HdImage::looksByteSwapped()`
(AHDI partition ids / 55AA mark readable only after a pair swap) now serves both buses: IDE swaps the data port, ACSI
swaps each sector it moves. Verified: root sector checksum $1234, then ~9800 sector reads to the XaAES desktop.
MiNT stopped after "SCC serial driver": the driver provokes an external/status interrupt from the baud rate generator
(zero count) and waits for it in RR3. `AtariScc` ($FF8C80-87) replaces the plain-storage window with a Z8530 model
following Hatari's scc.c (reimplemented): WR0 pointer/commands, RR0/RR1/RR2/RR3, BRG zero-count (WR12-14, PCLK 8 MHz or
RTxC 3.672 MHz), transmitter with TBE/all-sent and byte timing from WR4/WR11 (host sink `onTransmit`), receive FIFO
(`receive()`), the six IP bits with the IUS chain, master interrupt enable, vectored INTACK (WR2, VIS/NV/status-high),
software INTACK via RR2. Level 5, gated by VME mask $FF8E0D bit 5 (`updateIpl`), vector in `readIrqVector`.
esp32ste also models the SCC DMA controller ($FF8C00-1F, GPIP 2) — not done here. No host serial backend yet (the
characters sent on a channel go to `onTransmit`, unconnected).
Also: `WST_DASM` values starting with `1` mean "the current PC" — prefix a zero for addresses like $185A.

## TT: RTC year base, US backslash, IKBD trace state

- TT NVRAM/RTC year register counts from 1968 (Hatari falcon/nvram.c: host year - 68); we returned year % 100, so a 2026 host
  showed 1994 on the TT desktop. Now `tm_year - 68`.
- Host keyboard: the ANSI/US backslash key above Enter (SDL_SCANCODE_BACKSLASH) now sends the ST key $60 (`\` / `|` in the UK map);
  the ISO `#` key (NONUSHASH) sends $2B. Before, the US backslash gave `#`.
- `WST_IKBD_TRACE` also prints the mouse mode / paused / joystick state after each command (to chase the mouse that stays still after
  FreeMiNT restarts AES when the video resolution is changed from TeraDesk; not diagnosed yet).
- FreeMiNT card.img on the TT: with fVDI (02FVDI.PR, Falcon-oriented Videlity driver) renamed away, XaAES comes up in TT medium;
  TT high with the mono monitor was reported unusable (not investigated). Resolution changes from TeraDesk restart AES and the mouse
  stops (open).

## FreeMiNT card.img: video mode is xaaes.cnf `screendev` (TT High verified)

The distro's XaAES config (C:\MINT\1-19-CUR\XAAES\XAAES.CNF) ships `screendev = 5` / `modecode = 27`: the Falcon VsetMode path, which a TT
does not have — XaAES then draws a low-resolution layout in the top-left corner (also with fVDI, the Falcon-oriented Videlity driver in
AUTO, still loading). Working TT settings: remove fVDI (`AUTO\02FVDI.PR` -> `.OFF`) and set `screendev` = 6 (TT medium 640x480x16),
8 (TT high 1280x960 mono, needs `video.monitor: "mono"`) or 9 (TT low 320x480x256). Verified headless: TT High with `screendev = 8`
fills the 1280x960 screen. The same-length text patch of an image file into a *new* overlay is scripted outside the repo (read-only image).
An earlier mouse freeze after changing resolution from TeraDesk did not recur; MiNT sent only 6 IKBD commands around the AES restart.

## DMA sound on the TT: tested with a real 68000 program

The TT030 has the STE-compatible stereo 8-bit DMA sound (same registers $FF8900-$FF8925), which `AtariSteAudio` serves on any `isSte_`
machine. Before this it was only reviewed by reading code. A 100-byte supervisor-mode PRG (frame start/end registers, mode 1 = stereo
12517 Hz, control = play once, wait for the play bit to clear, Pterm) was run from the AUTO folder on TOS 3.06 / 68030 / 68882 / TT-RAM:
the DMA played (`dmaplay_frames=10` for 4000 bytes, ~8 frames expected) and the program returned to the desktop. Not tested: repeat mode,
mono, the other rates, the frame-end -> MFP timer A / GPIP 7 path, and buffers in TT-RAM (real hardware reaches ST-RAM only).

## TT DMA sound rates, WST_PERF, music disk

- The TT030 DMA sound runs from the 32 MHz clock: Hatari dmaSnd.c uses 6292 / 12584 / 25168 / 50337 Hz (STE 6258 / 12517 / 25033 / 50066).
  `AtariSteAudio::setTt()` selects them; the STE table now also uses the exact 12517 / 25033 / 50066 instead of 6258 << n.
- Worker diagnostic `WST_PERF=1`: once a second prints the emulated frames per host second (50 = real time) and the audio queue
  min/max and empty-queue loops, to tell a chopped sound caused by emulation slower than real time from a DMA problem.
- Test media (outside the repo): `audio.st` (5 synthesized WAVs) as floppy A and `music.img` (24 MB AHDI, 3 MP3 copies) as ACSI 1 in the
  `TT-FreeMiNT-Direct` profile. The first FAmp/WAV tries sounded very chopped (cause not yet measured).

## Worker audio cushion, DMA trace, frame_dump WAV

- Chopped WAV playback was the host audio queue, not the DMA: the worker kept the SDL queue at 0-28 ms (just in time), so any scheduling
  jitter underran it. When the queue is empty the worker now queues 80 ms of silence first; `WST_PERF=1` shows the queue at 20-100 ms and
  0 empty-queue loops, and the user confirmed the chopping is gone.
- `WST_DMATRACE=1` (any process) logs every write to $FF8900-$FF8925, every applied Microwire command and every DMA frame end to stderr.
  ANIPLAYER on the TT: whole file in one buffer, play once, only the 11 Microwire initialisation commands (no volume changes while playing).
- `wst_frame_dump` `WST_WAV=<file>` dumps the mixed 48 kHz stereo s16 output (raw, no header). A 440 Hz mono 12.5 kHz tone played by a
  small PRG on the TT gives a steady envelope (RMS 4450-4535 per 10 ms, peak 6336 = 100*128*0.5): the DMA / resampling path is not the
  source of the "volume rises and falls" the user hears with ANIPLAYER; other modes and the host audio path are still to be checked.

## Worker pacing by emulated frame time (fixes "beep beep" audio)

- Root cause of the pulsing WAV sound on the TT: the worker paced every emulated frame at a fixed 50 Hz, but the TT colour monitor runs
  ~59.9 Hz and TT high 70.7 Hz (NTSC ST modes 60 Hz too). A 60 Hz frame took 20 ms of wall time, so the guest ran at 83 % of real time
  (71 % in TT high) and the DMA made fewer samples than the 48 kHz device consumed; the queue ran dry periodically and the 80 ms silence
  cushion was heard as gaps ("BEEP BEEP" instead of a steady tone). A 2 s tone took >3 s. The DMA buffer in RAM was intact (`WST_DMATRACE`
  now also prints the peak per KB of the buffer when a frame starts: constant 100 for the 440 Hz tone).
- The worker now advances the frame clock by the emulated duration of each frame (`totalCycles()` delta / 8021247 Hz, clamped to 5-40 ms,
  else 20 ms). `WST_PERF` shows ~71.4 emu frames/s on TT high (real time = the machine's own rate), queue 90-125 ms, 0 empty loops.
  The user confirmed all WAVs now play perfectly. This also makes the guest (e.g. MP3 decoding) run at its real speed.
- ctest: 16/16 passed.

## MP3 on the TT030 and mxPlay 2.1.2 (not usable: no 16-bit codec)

- Guest speed measured with a register-loop benchmark PRG (2,000,000 x `subq.l #1,d4` + `bne`, caches on, 68030 @ 32 MHz): 150 ticks of
  `_hz_200` = 0.75 s emulated, ~12 cycles per iteration, ~5 MIPS. The host keeps real time (`WST_PERF`: 71 frames/s in TT high, audio queue
  never empty), so a slow MP3 start / loops / noises are the software decoder not keeping up on a TT030 without DSP, not the emulator
  starving. ANIPLAYER with a reduced configuration plays acceptably but uses all the CPU; the user decided to leave it as is.
- mxPlay 2.1.2 (README says "TT030/Falcon030") refuses to load its `mpg` plugin on the TT: "Plugin requires DMA sound system!". Source
  (github.com/mikrosk/mxplay, `system.c`, read through a page summariser, constants not seen): `g_hasDma` is set only when the `_SND` cookie has the
  16-bit codec bit (Falcon); the STE/TT 8-bit DMA bit does not count. TOS 3.06 on the emulated TT publishes `_SND` = 3 (YM + 8-bit DMA),
  as a real TT does, so this is a limit of the program. Faking the bit is not advised: the plugin would drive the Falcon codec registers
  that the TT (and `AtariSteAudio`, 8-bit only) does not have.
- The test disk `mxplay.img` was removed from the `TT-FreeMiNT-Direct` profile (it was ACSI unit 2, overlay mode).

## TT SCU: mask access resets the pending requests; DMA sound repeat mode checked on the TT

- Hatari scu_vme.c: reading or writing the system interrupt mask ($FF8E01) resets all pending system interrupt requests, and the state
  register $FF8E03 returns the pending bits *before* the mask. `StMachine` now clears `vblPending_` / `hblPending_` on any access to
  $FF8E01 (TT only) and returns the raw pending bits from $FF8E03. Not modelled: the latched IRQ1 software request is still derived from
  the interrupter register ($FF8E05), which Hatari clears with the state.
- Verification: TOS 3.06 desktop identical before/after (same `_hz_200` and VBL counts); FreeMiNT from `card-direct.img` (read-only) boots
  the same way with and without the change (9190 reads, XaAES up). ctest 16/16.
- DMA sound repeat mode on the TT with a real program (supervisor PRG, 1000-byte mono buffer at 12584 Hz, control = 3 for 1 s): 12 frame
  ends in 1 s (expected 12.6). `WST_DMATRACE` shows each loop.
- RC146818 alarm / periodic / update-ended interrupts (IRQ line on the second MFP GPIP6) are not implemented. Hatari notes that only
  Atari System V Unix uses the periodic timer; nothing in TOS, FreeMiNT or the usual software needs it.

## DMA sound closed: rates, GPIP7, Timer A, address range

- Real programs on the TT (TOS 3.06, 68030 @ 32 MHz, 1 KB-4 KB buffers, supervisor PRGs run from AUTO):
  - GPIP 7 follows Hatari/ST-STE behaviour: colour monitor reads 0 while the DMA plays and 1 after ($7E / $FE); TT mono reads 1 while
    playing and 0 after ($FE / $7E) (monitor-detect XOR "playing").
  - MFP Timer A in event-count mode (TACR = 8, TADR = 255) counts one event per frame end (TADR 255 -> 254 after a play-once buffer).
  - Repeat mode: 12 frame ends in 1 s for a 1000-byte mono buffer at 12584 Hz.
- `testDmaRates` (phase_g_tests.cpp): in every mode (mono / stereo x 4 rates) and for the STE and TT030 clocks, a 1 KB loop raises the
  expected number of frame-end events per second (bytes per second / 1024); a frame start at the top of the 22-bit DMA address
  space with a small RAM plays silence and never reads outside the RAM.
- The DMA address registers have 22 bits (frame start/end up to $3FFFFF), so TT-RAM ($01000000 and up) is not reachable, as on the
  real hardware: players must keep their buffers in ST-RAM (FreeMiNT allocates them there for the DMA drivers).
- Hardware not modelled: on the real TT the Timer A input of the frame end is delayed by ~32 cycles (Hatari ignores it too).

## NatFeats + ETHERNET (nfeth) on the TT, loopback test backend

- New `natfeats.{h,cpp}`: NatFeats opcodes `$7300` (get id) / `$7301` (call), intercepted in `StMachine::executeInstructions` (the opcode is read from the prefetch queue, the host does the call and steps over the 2 bytes, the guest stub's `rts` follows). Opt-in (`network.mode = "nfeth"`, `StMachine::enableNatFeats`), otherwise the opcodes stay illegal instructions. Features: NF_NAME, NF_VERSION, NF_SHUTDOWN, NF_STDERR, ETHERNET (ids = (index + 1) << 20, protocol from FreeMiNT `nfeth_nfapi.h` / ARAnyM `ethernet.cpp`: API 5, sub-functions 0-11, one frame slot per unit, interrupt acknowledge through `XIF_IRQ`, interrupt level 3 autovector, level-sensitive until acknowledged; MAC `00:41:45:54:48:30`).
- The interface is a `NetBackend` (send / non-blocking receive). Only `LoopbackBackend` exists: ARP replies and ICMP echo for `10.0.2.2` / `10.0.2.3`. `testNatFeats` (phase_g_tests) runs the protocol the way the driver does (probe, ids, API version, MAC, IP strings, ARP request -> reply, ICMP echo with checksum verification, interrupt and acknowledge).
- Real program on the TT (PRG run from AUTO): `NF_ID("ETHERNET")` = `$500000`, `GET_VERSION` = 5, `GET_MAC` = 00:41:45:54:48:30, so the `$7300` / `$7301` stubs work from the emulated CPU.
- FreeMiNT 1.19 from `card.img`: `nfeth.xif` printed "NatFeat not found". Traced with `WST_ITRACE` (new in `wst_frame_dump`: instruction trace of an address range) and `WST_DASMFILE`: the driver reads `KERNEL->nf_ops` (offset $DC of the kernel entry table) and it was 0. The FreeMiNT sources show `nf_ops` is set only in kernels built with `-DWITH_NATIVE_FEATURES`: `mintara`, `mint030h`, `mint000h`, `mintdeb`; the stock `mint030.prg` is not. With `mint030h.prg` renamed to `mint030.prg` the driver finds `ETHERNET`, reads the version, the MAC of the 4 units and the level, and `ifconfig eth0 ... up` starts unit 0 (`XIF_START`). `mint030h.prg` is the Hades build (`OLDTOSFS`: no FAT driver of its own); it booted to XaAES here with HDDRIVER (9162 reads).
- `nfeth.xif` must be in the system folder root: the TCP/IP stack loads the `.xif` of that folder; the `aranym` subfolder is loaded only when `NF_NAME` is "ARAnyM".
- Hard-linking a directory entry (same cluster chain) is how the test copy got `NFETH.XIF` in the root without copying data (`fatlink.pl`, scratch tool).
- Test profile `TT-FreeMiNT-Net` (not in the repo): a 4 GB copy of `card-direct.img` as `card-net.img` (overlay mode) with the kernel swap, `NFETH.XIF` in the root, `mint.cnf` lines `ifconfig eth0 addr 10.0.2.15 netmask 255.255.255.0 up` / `route add default eth0 gw 10.0.2.2`, `network = nfeth / loopback`. Not yet verified: TX/RX with real traffic (needs `ping` from a guest shell) and the real network (libslirp backend).

## nfeth verified with ping (loopback backend)

- TT-FreeMiNT-Net profile (kernel `mint030h.prg` as `mint030.prg`, `nfeth.xif` in the system folder, `eth0` 10.0.2.15): from an xterm, `ping 10.0.2.2` gets 27 of 27 replies (0 % loss), the ARP exchange included. `WST_NFTRACE=2` log: 1 ARP request, 27 echo requests, 28 `READBLOCK` (ARP reply + 27 echo replies), 140 interrupt polls; the guest resolver also sent 4 DNS queries to 8.8.8.8 (UDP 53), which the loopback backend does not answer (only the gateway addresses exist there).
- `WST_NFTRACE=2` (new) prints also the interrupt/length polls and the first 48 bytes of each transmitted frame.
- The earlier run that logged 406 transmitted frames and a single received one (the ARP reply) was a `ping 192.168.0.1`: outside the subnet, so it went to the gateway `10.0.2.2`, and the loopback backend only answers echo requests whose destination is `10.0.2.2` / `10.0.2.3`. Expected, not a driver or interrupt fault.

## libslirp NAT backend (`network.backend = "slirp"`)

- Feasibility: `libslirp` 4.9.0 and its dependency `glib` 2.84 (plus pcre2, libiconv, libffi, gettext, zlib; meson and msys2 as host tools) build for `arm64-windows` through vcpkg. The first build took about 55 minutes (gettext/glib under msys); after that the binary cache restores them in seconds. `vcpkg.json` now lists `libslirp`; the DLLs (`slirp-0.dll`, `glib-2.0-0.dll`, `iconv-2.dll`, `intl-8.dll`, `pcre2-8.dll`) are copied next to `worker.exe` by vcpkg's app-local deployment.
- `src/core/slirp_backend.cpp`: `SlirpBackend : NetBackend` (IPv4 only; network 10.0.2.0/24, gateway 10.0.2.2, DHCP start / guest 10.0.2.15, DNS 10.0.2.3; `disable_host_loopback`, so the guest cannot reach host services bound to 127.0.0.1). The guest frames go to `slirp_input`; frames from libslirp are queued by the `send_packet` callback (cap 256). Sockets are polled with `WSAPoll` (fill / poll / revents mapping IN, OUT, PRI, ERR, HUP) and libslirp's timers run from the same poll. `NetBackend` gained `poll()`, called from `NatFeats::tick()` (about every 20000 cycles) even when the one-frame receive slot is busy, so TCP/UDP sockets keep being serviced.
- The CMake side is optional: without libslirp (or off Windows) `WST_HAVE_SLIRP` is not defined and `makeSlirpBackend()` returns `nullptr`; the worker then prints that the backend is not available and leaves NatFeats off.
- `testSlirp` (phase_g_tests): ARP request for 10.0.2.2 gets the ARP reply from libslirp, and an ICMP echo to 10.0.2.2 gets an echo reply addressed to 10.0.2.15 (no host network needed).
- First field run crashed the worker on the first `ping`: libslirp keeps the `SlirpCb` pointer (it was a constructor local) and, with `SlirpConfig.version = 4`, calls the deprecated `register_poll_fd` / `unregister_poll_fd` callbacks, which were NULL when the first host socket was created. Fixed: callbacks live in the object, config version 6, the deprecated pair is set to no-ops. Reproduced and verified with `WST_SLIRP_NET=1 wst_phase_g_tests` (new optional real-network check, installs a crash reporter): a DNS query for example.com through 10.0.2.3 returns a 71-byte answer.
- Known limit: ICMP echo to external hosts is not answered on Windows (libslirp needs a raw ICMP socket = administrator; the UDP-echo fallback gets no reply). Documented in `docs/config.md`; TCP/UDP are unaffected.

## Host services for the guest (`network.hostAccess`)

- `network.hostAccess` (profile, default false) turns off libslirp's `disable_host_loopback`: with it on, connections from the guest to `10.0.2.2` reach services listening on the host's `127.0.0.1`. Meant for a host-side helper such as a web rendering proxy (WRP) for browsers that lack modern TLS or need too much memory. Off by default so the guest cannot reach anything on the host unless asked.
- Field result with the `TT-FreeMiNT-Net` profile (libslirp): `ping 10.0.2.2` 4/4; the guest resolver reaches 8.8.8.8 (reverse name `dns.google` shown by `ping`); NetSurf loads pages (HTTP + TLS), HighWire showed "Header timeout" on `http://frogfind.com` (not analysed yet; the backend alone completes a TCP handshake and an HTTP GET with that server in `WST_SLIRP_NET=1 wst_phase_g_tests`). NetSurf (recommends 48 MB) died with 16 MB of TT-RAM; the test profile now has 64 MB.
- WRP (host, `-l 127.0.0.1:8080`) from the guest through `network.hostAccess`: opened from HighWire at `http://10.0.2.2:8080`, and the native WRP client **Archaic** (`archaic-mint.prg`, default address `http://10.0.2.2:8080/`) works (slow on the 68030, as expected). Archaic was added to the test profile as a second ACSI disk (`archaic.img`, 8 MB made with `wst_mkdisk --ahdi`, overlay mode) instead of touching `card-net.img`. Session log clean: no `worker-crash.log`, no host fault. Network work considered closed: NatFeats ETHERNET + libslirp NAT (DNS, TCP, UDP, ping to 10.0.2.2/3), optional host access. Known limits: ICMP echo to external hosts (Windows), IPv4 only, no port forwarding.

## Tray: "Start profile" submenu, one instance per profile

- `wst-tray`: new **Start profile** submenu listing `<config>/profiles/<Name>` (`listProfiles`); choosing one starts `worker.exe --profile-name <Name>` (same flags as the `stexec` selector). A profile that is running is ticked and choosing it raises its window. The submenu also has "Open profiles folder". Replaces the idea of the fake `DESKTOP.PRG` as the main way to start a machine; the `stexec` selector and the stub still work.
- `worker`: a session started with `--profile-name` and no program is now locked per profile (`profile:<name>`, case-insensitive), so a second launch focuses the running window and exits instead of starting a second machine on the same disk images (a risk with `direct` images). The window title and the tray's instance list show the profile name. Sessions with no profile are still not locked; programs keep their per-program lock.
- Verified: two `worker --profile-name TOS306-TT` launches: the second prints "Already running: TOS306-TT (focused)" and exits with code 0; `tos306-tt` (other case) is refused too. The menu itself was not clicked (no automation of the shell), it is a plain Win32 popup built like the existing items.

## Profiles tab in the settings page (create / edit / duplicate / delete / start)

- New **Machines > Profiles** tab in the tray's settings page (loopback web UI). It lists `<config>/profiles/<Name>` with a one-line summary (CPU, clock, TT-RAM, disks, network) and a "running" flag, and offers Start, Edit, Duplicate and Delete, plus "New profile" from a template (STE, ST, TT030, TT030 for FreeMiNT with network, empty). The editor has forms for machine, floppies, video, audio/input and network, and tables for hard disks (bus, unit, image, writes) and GEMDOS drive folders, with the native Browse dialogs (a new `hd` filter for disk images). The page is built with DOM calls and `textContent`, never `innerHTML` with file names.
- API (all behind the per-session token, loopback host and origin checks; the profile name always travels as the `name` query parameter): `GET /api/profiles`, `GET|PUT /api/profiles/item`, `POST /api/profiles` (`{name, template}` or `{name, from}`), `GET /api/profiles/info`, `POST /api/profiles/delete`, `POST /api/profiles/start`.
- Names: one folder name of at most 64 characters, no `\ / : * ? " < > |`, no control characters, no leading dot or space, no trailing dot or space, no reserved Windows names (CON, NUL, COM1...); a clash is detected case-insensitively.
- Saving turns image, ROM and folder paths that lie inside the profile folder into relative ones (the folder stays one movable unit); paths elsewhere stay absolute.
- Duplicate copies only `profile.json` with absolute paths: the copy shares the original's disk images and starts with no overlays (they live inside each profile's own folder).
- Delete asks for confirmation with the number of files, the size of saved disk changes and any large file inside the folder (images kept inside the profile go too), refuses while the profile is running or if the folder is a link, and moves the folder to the Recycle Bin (`FOF_ALLOWUNDO`; `FOF_WANTNUKEWARNING` makes Windows ask before deleting permanently if it is too big for the bin).
- Not done on purpose: **rename**. Overlay file names are derived from the full path of the disk image, so renaming a folder that holds its images would orphan the saved changes. Use Duplicate + Delete, or move the folder by hand and rename the overlay files.
- Tests (`phase_m`): name validation, templates, case-insensitive clash, relative-path saving, duplicate, info, 404/400 paths; with `WST_TEST_RECYCLE=1` it also moves a duplicate to the Recycle Bin for real (verified).

## Drag and drop onto the emulator window

- Reference: Hatari `floppy.c`/`fdc.c` media-change handling. TOS detects a changed disk only through the write-protect line (WPT): an empty drive reads WP set, and TOS polls each drive every 8 VBLs (16 with two drives), so the "empty" phase must last at least 16 VBLs.
- `AtariDmaFdc::ejectDisk(drive)` flushes the disk and leaves the drive empty; an empty drive now reads **write protected** in the type I / write-command status (`readStatus`). Test: `phase_f` `testEject` (disk in = WP clear, ejected = WP set, new disk = WP clear).
- `worker`: SDL `DROPBEGIN/DROPFILE/DROPCOMPLETE` collect the dropped paths. A single `.st`/`.msa` replaces the disk in A: (mode from the profile's `floppyA.mode`; with no setting the safe **overlay** mode: the original file is never modified). Anything else (files, folders, several items) is copied to a temporary folder, packed with `buildHostFloppy` into a 720K FAT12 floppy (8.3 names) held in memory only, and inserted in A:; more than ~700 KB is refused with a message. The old disk is ejected at once and the new one goes in 40 VBLs later (about 0.8 s), so TOS sees the media change and refreshes the A: window.
- Feedback: a short notice appended to the window title for 6 seconds.
- Limits: floppy A: only; the transfer floppy is not saved back (copy the files out inside the guest). Not tested by clicking a real drop (no synthetic OS drag source is used); the logic is covered by the FDC test and a build.
- Follow-up: Ctrl held at drop time inserts the disk immediately and resets the machine (boot from the dropped image). Reason: a game disk such as H.E.R.O. (non-DOS boot sector, 0 reserved sectors) boots fine from a profile but shows "Data on the disk in drive A: may be damaged" when opened from a running EmuTOS desktop, with or without the eject (reproduced headless with `wst_frame_dump`, new `eject`/`insert` script commands).
- Follow-up 2: dropping a single `.st`/`.msa` now asks (SDL message box: restart and boot / insert only / cancel); Ctrl skips the question and restarts. The box is modal, so emulation pauses while it is open. Files and folders (transfer floppy) are inserted without asking.
- Follow-up 3: the question is asked only for boot disks: boot sector whose 256 words add up to 0x1234, or an `AUTO` folder in the root directory (root located as TOS does, 1 boot sector + FATs, ignoring the BPB's reserved-sector field). H.E.R.O. qualifies by its `AUTO` folder (its boot sector checksum is 0x1A12, i.e. not executable; the game starts from the packed AUTO program). Other images are inserted silently.
- Follow-up 4: the question uses the native Windows message box (`MessageBoxW`, Yes/No/Cancel) instead of the SDL one, which clipped its buttons and grew as wide as the file name; long names are shortened in the text.

## Paste text into the guest

- Reference check: Hatari (fork source) has no clipboard support, only a "maybe" note in `natfeats.c`; the choice was made independently. Options weighed: (1) typing the text as IKBD key events (works with every OS, no guest software), (2) stuffing the BIOS keyboard buffer (needs the iorec address per TOS version, MiNT/MagiC replace it), (3) the GEM clipboard file `\CLIPBRD\SCRAP.TXT` (needs a guest folder visible to the host, and only helps programs that use scrap). (1) was implemented.
- `src/core/paste_keys.h`: `wst::textToKeys` (US layout; Shift wrapped around shifted symbols; CR/LF/CRLF = Return; Tab; non-ASCII skipped, UTF-8 continuation bytes not counted twice). Test: `phase_f` `testPasteKeys`.
- `worker`: Ctrl+Shift+V or Shift+Insert reads `SDL_GetClipboardText`, queues Ctrl/Shift/Alt releases followed by the keys, and the frame loop sends two events per VBL. The title notice shows the count and skipped characters.
- Not done: guest-to-host copy; layouts other than US; a progress/abort key.

## GEM clipboard bridge (prototype)

- Reference check: Hatari has no clipboard code; the design follows the GEM convention (`SCRAP.*` in the folder `scrp_read` returns) and the user's idea of answering `scrp_*` in the emulator.
- `GemdosBridge::enableClipboard(dir)` maps a hidden drive (highest free letter; not in `_drvbits`) to `dir`, and hooks trap #2 through a new cartridge stub (`kCartTrap2`). AES opcodes 80/81/82 are answered from the host (path `X:\CLIPBRD\`, success; 82 removes `SCRAP.*`); everything else, VDI included, continues to the previous vector.
- Pitfall found: hooking trap #2 before the AES handler exists makes the AES handler (EmuTOS keeps the previous vector and calls it for VDI) chain back into the stub: an endless loop (235k VDI calls, then a reboot). The hook is therefore put over a vector only after a different one has been seen first, and re-checked at each GEMDOS call because EmuTOS rewrites trap #2 when a program starts.
- `src/core/clip_text.h`: UTF-8 to Atari ST charset (0x80..0xBF and a few above), LF to CR LF, CP/M 0x1A end marker; test `phase_f` `testClipText`.
- Worker: every 25 VBLs compares the Windows clipboard text and `SCRAP.TXT` (timestamp + size) and copies the one that changed.
- Verified headless: `scripts/guest-tools/mkcliptest.pl` builds a hand-assembled TOS program (`appl_init`, `scrp_read`, Fcreate/Fwrite) that, run in EmuTOS 1.4 through `wst_frame_dump` with `WST_CLIPDIR`, wrote `<dir>/CLIPBRD/SCRAP.TXT` with the expected bytes. Field result: QED in EmuTOS 1.4 copies text Atari to Windows and Windows to Atari. FreeMiNT/XaAES does not work (MiNT replaces the GEMDOS vector, so the cartridge hook is never reached). Still unverified: TOS 1.x/2.06 ROMs.
- Follow-up (typed paste fixed): with a UK ROM (TT-FreeMiNT uses TOS 3.06 UK) the US scancode table typed wrong symbols (Shift+2 is `"`, Shift+' is `@`, `#` on the 0x2B key, `\` on the extra 0x60 key). Paste now reads the guest ROM's own keyboard tables (`findKeyLayout`: 128-byte unshifted block with the fixed keys in place followed by the shifted block with capital letters; located in TOS 3.06 UK, TOS 1.62 UK, TOS 2.06 UK and EmuTOS 1.4 US) and builds each character from them, including ST-set accents where the table has them. Test: `phase_f` `testLayout` with a UK-like table. The US table stays as fallback.

## NatFeats CLIPBRD (FreeMiNT clipboard)

- Reference check: FreeMiNT `hostfs.xfs` forwards everything to the NatFeat HOSTFS (large); the clipboard is served by `aranym.xfs` through the much smaller NatFeat `CLIPBRD` (ARAnyM `nfclipbrd_nfapi.h`, version 1). The user's FreeMiNT install has neither module; the prebuilt ones are in the FreeMiNT snapshot. Full HOSTFS is left for later.
- `NatFeats`: `ClipboardHost` interface, `setClipboard`, feature index after ETHERNET when both exist; `clipCall` implements OPEN/CLOSE/READ/WRITE with a buffer handed to the host on CLOSE (16 MB cap).
- Worker: `SdlClipboard` (SDL clipboard) when `clipboard.nf` is on; tray Profiles editor selector; test `phase_g` (ids, read, sliced read, write on close, empty clipboard, unknown function).
- Verified by the user in FreeMiNT 1.19 on the TT profile (QED, XaAES `clipboard = u:\host\clipbrd\`): text both ways. First attempt failed only because the stock `mint030.prg` has no NatFeats; the NFTRACE log showed just the kernel's NF_VERSION/NF_NAME queries and no CLIPBRD, and `mint030h.prg` fixed it.

- Follow-up (typed paste on FreeMiNT): with Ctrl+Shift+V the guest lost letters and the space opened a console (keys Ctrl-ish in QED). Paste now has its own system key, **F9** (nothing is forwarded to the guest, like F8 for the joystick), host keys are ignored while pasting (Esc cancels), events are one every 2 VBLs (`WST_PASTE_GAP`), and the start waits (3 s at most) until Ctrl/Shift/Alt are up in Windows.
- Root cause of the lost letters (`a c e f g` and the space): `findKeyLayout` copied the 128-byte tables with an element loop that the optimizing MSVC ARM64 compiler turned into wrong code (`unshift[0x1E]` = 0x17 instead of 0x61 for the TOS 3.06 UK ROM); Debug builds and the unit tests were fine. Reproduced outside the worker with `/O2`; the copy is now `memcpy`. Diagnostics left in, off by default: `WST_PASTE_TRACE` (text, layout and every key sent), `WST_ACIA_TRACE` (every byte the guest reads from the keyboard ACIA). Verified by the user in FreeMiNT xTerm: `ABCDEFG abcdefgh` arrives complete.

## NatFeats HOSTFS (host folders for FreeMiNT)

- Reference check: ARAnyM `hostfs.cpp` / `hostfs_nfapi.h` (API 4) read for the call arguments, the structures (fcookie 12 bytes, FILEPTR: links@0 flags@2 host handle@4 fc@12, DIR: index@12 flags@14 handle@18, XATTR, STAT64), the 8+3 name transform, error codes, pathconf, fscntl and ioctl semantics; the FreeMiNT `hostfs.xfx` is a thin forwarder. The user's FreeMiNT folder already holds `hostfs.xfx` from the snapshot.
- `src/core/hostfs.{h,cpp}`: `HostFs` implements XFS_INIT/ROOT/LOOKUP/CREATE/GETDEV/GETXATTR/STAT64/CHATTR/CHMOD/MKDIR/RMDIR/REMOVE/GETNAME/RENAME/OPENDIR/READDIR/REWINDDIR/CLOSEDIR/PATHCONF/DFREE/READLABEL/FSCNTL/RELEASE/DUPCOOKIE and DEV_OPEN/READ/WRITE/LSEEK/IOCTL/DATIME/CLOSE with `std::filesystem` and the C runtime. Cookies hold small node ids (the host path of the node), open files hold the C runtime fd in the FILEPTR position field, directories a snapshot of their entries.
- Differences from ARAnyM: the host folder comes from the profile only; file names are validated (no separators, streams or device names); links, mknod, sync and label writing answer "invalid function"; timestamps are DOS words or UTC longs depending on the driver flag `FS_EXT_3`, with the kernel's "now" time-zone correction.
- Wiring: `NatFeats` registers `HOSTFS` after `CLIPBRD`; profile `storage.hostfs`; worker message `HOSTFS: H: = <path>`.
- Test `phase_g` `testHostFs` (temporary folder): version, drive bits, init (a letter outside the profile is refused), root, lookup in any case and with the long name, escapes refused, parent of the root, open/read/seek/close, create/write/rename/remove/mkdir/rmdir with the right errors, directory listing with long and 8+3 names (found again by the short name), getname, dfree, pathconf, label, dupcookie/release and a read-only drive.
- Verified in a real FreeMiNT guest (readonly drive F: listed and readable). Gotcha: `hostfs.xfx` must be renamed to `hostfs.xfs` or MiNT never loads it (no `NF id "HOSTFS"` in the trace). Direct (write) mode not yet tested. Tray Profiles editor now has a "Host folders for FreeMiNT" table (letter, folder, Direct|Read-only).

## Clipboard pictures: SCRAP.IMG (GEM Bit Image / XIMG)

- `src/core/gem_img.{h,cpp}` (portable): `decodeGemImg` reads IMG/XIMG (1-8 planes; pattern runs, solid runs, literal strings, vertical replication `00 00 FF n`; XIMG RGB palette 0..1000, black/white for 1 plane, the 16 standard VDI pens otherwise, grey ramp above; size limits; a cut file keeps its decoded lines), `encodeGemImg` writes XIMG (exact palette up to 256 colours, else median-cut over a 5-bit histogram, no dithering; 1/2/4/8 planes; plain IMG for pure black and white; repeated lines folded), `fitWithin` shrinks with a box filter.
- `src/worker/win_clip_image.{h,cpp}` (Windows only): reads `PNG` (WIC, alpha flattened on white) or `CF_DIB` (GDI `StretchDIBits` into a 32 bit section, so every depth and BITFIELDS work); writes `CF_UNICODETEXT` + `CF_DIB` (24 bit, bottom-up, rows padded to 4) + `PNG` in one clipboard transaction; `GetClipboardSequenceNumber` detects changes (the worker's own writes are remembered so a picture is never bounced back).
- Worker sync loop (`clipboard.sync` folder): handles `SCRAP.TXT` and `SCRAP.IMG` in both directions; `SCRAP.GEM` is never touched.
- Test `phase_g` `testGemImg`: black/white round trip identical, every prefix of a file decodes or fails cleanly, hand-made XIMG (palette, literal, solid, pattern run), colour round trip (exact) and a gradient (quantized), `fitWithin` size.
- Not verified yet with a real guest program; the Windows side (PNG/DIB) has no automated test because it would overwrite the user's clipboard.

## `clipboard.folder`: the FreeMiNT clipboard as a HOSTFS drive

- Reason: ARAnyM's `aranym.xfs` is the RAM filesystem plus a `scrap.txt` pipe (wiki gem_clipbrd: "all other files in the clipbrd folder are written/read from RAMdisk space"), so pictures never reach the host through CLIPBRD.
- Profile key `clipboard.folder` (one letter): the worker creates `%TEMP%\wst-clip-<pid>\CLIPBRD`, adds it to the HOSTFS mounts (read and write) and uses it as `clipDir` of the existing SCRAP.TXT / SCRAP.IMG sync; the GEMDOS-bridge clipboard is skipped when it is on. A letter used by `storage.hostfs` is refused with a message. Tray: Clipboard group.
- Verified in FreeMiNT: text both ways, and a picture copied in AniPlayer pasted into Windows Paint. Windows to guest picture: the generated XIMG (1280x358, 8 planes) opens correctly in zView; no guest program with Paste of pictures tried yet.
- Verified (AniPlayer, TT, FreeMiNT): a colour JPG copied in the guest arrives in Windows with its colours when the profile monitor is `color`; with `monitor: mono` the guest's palette is a grey ramp, so the exported XIMG (and the Windows picture) is grey. The converter is faithful to the file.

## Clipboard drawings: SCRAP.GEM (GEM VDI metafile) to Windows

- Reference: Seasip, "Format of GEM metafile (.GEM)" (https://www.seasip.info/Gem/ff_gem.html): 24-word little-endian header (-1, length, version, coords 0 = NDC / 2 = raster, extents, page size in 0.1 mm, flags), records `command, n_points, n_integers, subcommand` + points + integers, ended by -1; the escape 5/23 wrapper GEM Paint writes around an IMG.
- `src/core/gem_meta.{h,cpp}` (portable): `parseGemMeta` (a cut file keeps the records that arrived), `gemMetaHasDrawing`, `gemMetaBitmapName`.
- `src/worker/win_gem_player.{h,cpp}`: plays the records through GDI into an enhanced metafile (frame from the display's real size) and a raster of it (1x to 4x). Supported: v_pline, v_pmarker, v_gtext, v_fillarea, GDP bar/arc/pie/circle/ellipse/elliptic arc and pie/rounded rectangle/justified text, vr_recfl, vs_color, line type/width/colour, marker type/height/colour, text height/point/rotation/font/colour/effects/alignment, fill interior/style/colour/perimeter, vs_clip.
- Worker sync: a changed `SCRAP.GEM` that draws something wins over `SCRAP.IMG` unless the IMG is newer; the clipboard gets text + EMF + DIB + PNG in one transaction.
- Tools: `wst_gem_render in.gem out.png` renders a metafile with the same player (checked visually with a synthetic file: polyline, filled triangle, hatched bar, dithered circle, ellipse, arc, normal and bold text).
- Test `phase_g` `testGemMeta`: parse, every cut of the file, Paint wrapper with its IMG name.
- Not verified with a real guest program writing SCRAP.GEM yet.
- Checked with real metafiles from the user's disk (read only, rendered with `wst_gem_render`): a world map (`WCLOCK\WORLDCLK.GEM`, 150 records), a printed circuit board with text (`HARDWARE\simm\SIMM.GEM`, 4720 records) and two clip-art drawings with Artline-style sub-99 polylines and areas (`CAL\DATA\VEKTOR\COOLGIRL.GEM`, `SHOES.GEM`); all draw as expected. The extents come from the drawn points (the header extents are not always right, e.g. COOLGIRL), and the raster is shrunk so its longest side is at most 3000 pixels.

## Disk image editor (FAT12/16)

- `src/core/fat_image.{h,cpp}` (portable, no Windows API): `FatImage` works on the image file one sector at a time (a 4 GB card image is never loaded). Partition discovery: a FAT boot sector at sector 0 (floppy), a DOS MBR with primary and extended (EBR chain) partitions of type 01/04/06/0E, or an Atari AHDI root sector (`GEM`/`BGM` entries, `XGM` chains; start offsets of extended sectors are relative to their own sector and the XGM link to the first one). A raw-drive image with every byte pair swapped is detected with the same test as `HdImage::looksByteSwapped` and read/written through a swap. The BPB may declare a logical sector size above 512 (the user's `card.img` has 8192-byte sectors, 2 per cluster); every access is in logical sectors scaled to 512-byte units.
- Operations: `list`, `readFile`, `writeFile` (create or replace, space checked before anything is touched), `makeDir`, `rename`, `remove` (recursive), cluster chains with loop detection, directory growth in subfolders (the root cannot grow), both FAT copies written on flush. 8.3 names only; long-name entries and volume labels are skipped when listing.
- `createBlankFloppy` (360/720/1440 KB: geometry, media byte and FAT size follow the Atari/PC conventions) and `createBlankHdd` (same layout rules as `wst_mkdisk`, metadata sectors only, the rest is sized with `resize_file`).
- Tray: `/api/disk/{info,ls,new,put,get,edit}` and a Save dialog in `/api/pick?save=1`; the UI tab "Disk images". Writes are refused with 409 while any worker runs and for images that have an overlay under `<config>/overlays` or `<profile>/overlays` (file name starts with the image's `programKey`). Transfers report renamed (shortened) names and conflicts; the UI asks before replacing.
- Tool `wst_fatimg` (`new-floppy`, `new-hdd`, `parts`, `ls`, `get`, `put`, `mkdir`, `rm`).
- Tests: `phase_g` `testFatImage` (5 image kinds: three floppies, AHDI and DOS hard disks; create, nested folders, replace smaller/larger, empty file, 70 files forcing a subfolder to grow, rename, persistence after reopen, read-only refusal, remove frees every cluster, full disk refused without side effects, byte-swapped copy) and `phase_m` (HTTP: auth, create, add file and folder with long names, list, conflicts, extract, edit, overlay guard).
- Verified read-only on the user's images: `card.img` (swapped, BGM with 8 KB sectors, lists `AUTO`, `GEMSYS`, `HDDRIVER.SYS`...), `mag62wd.img` (two DOS partitions, `MAGIC.RAM`, `GEMSYS`...), `JUAU2.img` (14 DOS partitions through the extended chain).
- Not yet verified: that TOS/EmuTOS/MiNT boot and read an image created or edited here (next step: boot a profile with a new floppy/hard disk and copy a program).

## MIDI bridge (winmm)

- References: esp32ste `acia.c` (TDR + shift register, 10 bit times per byte, receive queue) and Hatari `midi.c` (TDRE set when TDR moves to the shifter; "Notator" case). The MIDI ACIA was a stub before (writes only busied TDRE for the keyboard's 7812 baud time, nothing was received).
- `AtariAcia`: `setMidiTx` (called from the emulation as each byte leaves the shifter, 2567 cycles at 8 MHz) and the thread-safe `midiReceive` queue (64 KB). A received byte lands in RDR every 10 bit times and waits while RDRF is still set (real hardware would overrun; waiting loses nothing when the handler is late). Master reset stops the transmitter. Works on every model (the ST has the port too).
- `src/core/midi_stream.h`: `MidiStreamParser` (running status, real-time bytes inside a message, SysEx, stray data and stray F7 ignored).
- `src/worker/win_midi.{h,cpp}`: output through `midiOutShortMsg`/`midiOutLongMsg` (SysEx buffers reaped when done), opened lazily; input through `midiInOpen` with callback, four 1 KB SysEx buffers. Profile keys `midi.out` / `midi.in`; tray: `/api/midi` (device names) and the Profiles page fields.
- Tests: `phase_g` `testMidi` (parser cases; ACIA TDRE/TDR/shift timing, byte order, receive pacing, no overrun when unread) and `phase_m` (`/api/midi`, key round trip).
- Checked with a hand-assembled PRG calling XBIOS `Midiws` on the release worker: the log shows `MIDI out: Windows default device` and `MIDI: output opened` when the byte leaves. `wst_midi_probe play` plays a chord on the GS synthesizer (the sound itself is for the user to confirm; MIDI in has no device on this machine, so it is untested).

## FPU (68881 / 68882)

- Already in place: a TT ROM attached a 68882 in `loadRom` (TOS 3.06 executes `FRESTORE`). New: `machine.fpu` (`none` | `68881` | `68882`, or a boolean) for 68020/68030 machines, wired in the worker next to the CPU model (`setCPModel`); ignored with a message on 68000/68010/68040 (the 68040 model is the EC040, no FPU). `WST_FPU=none|68881|68882` in `wst_frame_dump`. Tray: Profiles, Machine, FPU.
- Test `phase_j`: parse (names, booleans, an invalid name is dropped) and write-back.
- Run-time check on the TT: a hand-assembled PRG started from `\AUTO` under TOS 3.06 (68030mmu, 32 MHz, caches off) runs `FMOVE.L #2,FP0; FSQRT; FMOVE.D FP0,(A0)`, `FMOVECR #0,FP2` and `FMOVE.L #1,FP1; FATAN` and the stored doubles are `3FF6A09E667F3BCD` (sqrt 2), `400921FB54442D18` (pi) and `3FE921FB54442D18` (pi/4): exact.
- EmuTOS 256K on a 68030 sets the `_FPU` cookie from what it finds: `0` with `none`, `0x00040000` with the 68881 and `0x00060000` with the 68882, so it tells the two coprocessors apart (FSAVE frame size).
- Not covered (Moira limits): FSAVE exception/busy frames, packed decimal on the 68040, FPU timing.

## Installer and build pipeline

- `installer/wst.iss` (Inno Setup 6, ARM64 only, per-user, no elevation), `scripts/package-windows.ps1` (stages programs, DLLs, `ui`, the app-local VC++ runtime from `VCToolsRedistDir` or vswhere, EmuTOS images with a GPL notice, docs; builds the portable ZIP; calls ISCC when found) and `.github/workflows/build.yml` (ARM64 runner: vcpkg pinned to the manifest baseline, preset `ci-release`, EmuTOS 1.4 zips pinned by SHA-256, ctest with retry of failed tests, Inno Setup 6.7.4 pinned by SHA-256, artifacts, GitHub Release on `v*` tags). Nothing is installed on a developer machine: Inno Setup only exists on the runner.
- `stexec --register|--unregister` got `--quiet`.
- Checked locally: the ZIP stage from the release build (all programs, 9 DLLs, the 10 VC++ runtime DLLs, `ui`, 94 ROM/doc files; ZIP 15 MB) and a run of the staged `worker.exe` (finds the ROM next to it, starts a program). The workflow YAML parses. **Not run yet:** the pipeline itself and the `.iss` compile (they need the GitHub runner), and an install/uninstall on a clean machine.
- Dependencies of the programs: `MSVCP140`/`VCRUNTIME140` (shipped), UCRT (part of Windows 10/11), `SDL2`, `slirp` and its glib/pcre/intl/iconv/brotli DLLs (shipped).

## Pasti .STX floppy images

- `src/core/stx_image.{h,cpp}` parse the `RSY\0` container (format notes as in Hatari's `floppies/stx.c`, semantics only): per track the sector list with ID fields (track/head/sector/size/CRC), flags (variable timing, CRC error, RNF, deleted data, fuzzy), data, fuzzy masks, optional raw track image, revision-2 timing tables; plain tracks (sector data only) get standard ID fields and positions.
- `AtariDmaFdc`: an STX disk is detected by magic in `loadDisk`, is write protected and ignores overlays/savePath. Read Sector matches the ID by track/sector register against the physical track and waits for that ID field's angular position (300 RPM, track length from the image) plus the sector read time; reports RNF (also after 5 revolutions when absent), CRC error, deleted-data mark, non-512-byte sizes and returns random bits where the fuzzy mask is 0. Read Address returns the next ID field (sector register = its track number). Read Track returns the stored track image or one synthesized from the sectors with standard gaps and CRCs. Write Sector reports write protect; Write Track is unsupported (RNF).
- `.stx` is accepted as a boot floppy (worker argument, drag and drop, tray file picker, `programKind`, Explorer association/installer task).
- Not done: per-byte timing inside a sector and weak-bit behaviour in raw track reads (fuzzy bits are only applied to sector reads), Hatari-style `.wd1772` write-back, IPF/HFE. Tested with a synthetic STX (good, CRC-error, RNF, fuzzy sectors, read address, read track, write protect); Also checked with real files (Calamus 1.09n disk A, an etherne `ENEC.STX`): EmuTOS mounts them and lists the root directory. Copy-protected games are untested.
- **STX read DMA is progressive.** Turbo Out Run's loader polls the DMA address while a Read Sector runs (it waits for 6 bytes to arrive), so a copy at completion made it fail ("insert disk 2"). Read Sector on an STX now builds a plan (rotational wait for the ID, gap, data over the sector's read time, CRC bytes; multiple-sector reads follow the ids upwards with their own rotational waits, RNF after five turns when the next id is missing) and `stxSync()` moves the 16-byte blocks that are due whenever the DMA registers are read, when the command is forced to end (Force Interrupt keeps what already arrived) and at completion.
- Checked with real dumps (TOS 1.62, headless `wst_frame_dump`): Turbo Out Run (Kixx), 1943 (Kixx), Black Tiger, Bolo (ASH), Bomb Jack (Encore) reach their title/game; Lemmings 2 reaches its intro with **1 MB** of RAM (it uses addresses above 512 KB). Golden Axe (16 Blitz, HxC dump) fails the same way in Hatari, so that dump is not a reference for us.
- **STX Read Track** is progressive too: it starts at the next index pulse (the index status bit now follows the STX track length), then delivers the stored track image (or one built from the sectors) over one turn; Force Interrupt keeps what has arrived. The DMA sector count now drops each time 512 bytes have moved, as on the hardware.
- Batch run over 53 game dumps (TOS 1.62, 1 MB, headless): 1943, Bomb Jack, Black Tiger, Turbo Out Run (all 8 dumps), Skulldiggery, Another World (reaches its code-wheel screen), Super Space Invaders, Prince of Persia, Lemmings 2, Bolo and Forgotten Worlds disk 1 (asks for disk 2) run; the disk-2/3 data images show the empty desktop as expected. **Not working:** Golden Axe 16 Blitz dumps (also fail in Hatari), Night Breed Action Game disk 1 (white screen, not yet compared with Hatari) and **Night Breed Interactive Movie disk 1**, whose loader (trace-mode decryption keyed on a Read Track plus timed sector reads) works in Hatari but loops on track 0 sector 1 here; `ForgottenWorlds_..._Rev_Set1_Disk1of2_Dump0.scp.HxC.stx` is an empty 3.7 KB dump (track records of size 0) and is rejected.
- **FDC status bit 7 is MOTOR ON** (WD1772 on the ST has no READY input; Hatari returns 0x80 after a command). The status register now reports it for 9 revolutions after every command (and while busy); it used to be a "not ready" bit that was only set without a disk. Night Breed – Interactive Movie (Ocean) checks `status == $80` after each Read Sector and reread sector 1 forever; both Night Breed disk 1 images (Interactive Movie and Action Game) now boot. Found by comparing with Hatari's debugger (identical Read Track data and timing loops, D1 = $C62/$CFB for sectors 5/6), then reading the loader's FDC code at $215E. Test `phase_f` expectation updated accordingly.
- CI: the vcpkg step now passes on GitHub; the next failure was the EmuTOS 1.4 download (the 512k zip arrived with a different SHA-256 on the runner although the same URL gives the pinned hash locally, probably a SourceForge mirror page). The step now downloads with `curl.exe` and retries up to 4 times, still verifying the pinned hashes.
- **NuScummVM 0.6.0 (Monkey Island 1 and 2, Spanish, `D:\ATARI\SD_BACKUP\E9`) verified**: `worker --model ste --ram 4096 <MONKEYn.PRG>` with the default EmuTOS 256K runs through the GEMDOS bridge (200–280 MB of game data, too big for the simple floppy mode). General MIDI music through the Windows synthesizer and Microdeal Stereo Replay (STE DMA) sound work at full speed with mouse and keyboard (user-tested on Monkey Island 1 and 2). With TOS 2.06 the program was not started (desktop only), so EmuTOS is the right ROM for it.
- **Batch repeated after the motor-bit fix** (same 53 dumps, TOS 1.62, 1 MB): the only changes are Night Breed (both disk 1 images now boot) and Golden Axe 16 Blitz disk 1, whose two `aufit.1.3` dumps now run (credits and intro). The `HxC` Golden Axe dumps still say "Boot file not found" (also bad in Hatari), disk 2 images are data disks. Black Tiger differs only by game animation. Forgotten Worlds `Rev_Set1` disk 1 is still rejected: the file is an empty 3.7 KB dump.

## Floppy images inside ZIP files

- `src/core/zip_archive.{h,cpp}`: own reader (central directory, stored/deflate with a small inflate, CRC-32 check; no new dependency). `readImageBytes(path)` reads a plain file or `archive.zip|entry` (no entry = first disk image in natural order); `AtariDmaFdc::loadDisk` uses it for every floppy, so MSA and STX inside ZIPs work too. `flushDisk` never writes to an image that comes from a ZIP unless an overlay is set; the worker forces overlay mode for them.
- Worker: `.zip` as argument / drop target (only if it contains a disk image), `Ctrl+PageDown/PageUp` cycles through the images of the ZIP in A:. `programKind(".zip") = "game"`, tray pickers list `*.zip`.
- Test `testZip` (phase_g): a real archive made by .NET (deflate with a dynamic block and a stored block) is listed and extracted, wrong CRC and truncated archives are rejected, a hand-built archive checks natural order, default entry, `archive|entry`, a missing entry, and that the archive stays byte for byte identical while changes go to the overlay and come back on the next load. Checked with a real STX (1943) inside a ZIP: same result as the bare file, in `wst_frame_dump` and in the worker.
- **Programs in ZIP files**: `zipProgramNames` (`.prg/.app/.tos/.ttp`, shallowest first, then the entry named like the archive, then natural order) and `zipExtractAll` (refuses `..`, absolute paths and drive letters). The worker unpacks a ZIP without floppy images (or `archive.zip|dir/PROG.PRG`) into `<config>/zipcache/<key>-<size>-<mtime>/` once (a `.wst-done` marker; an older copy of the same archive is removed) and runs the program from there like a program folder. Test: order, full extraction with folders, unsafe names, no disks. Checked in the worker with a ZIP holding `tools/MSA.PRG` and a readme: the program starts.

## Roland MT-32 (Munt)

- `third_party/munt/mt32emu` (libmt32emu from release `munt_2_8_4`, LGPL 2.1+, unmodified) is built by CMake as `mt32emu-2.dll` next to the worker (`add_dependencies(worker mt32emu)`). The worker loads it at run time (`src/worker/mt32_synth.{h,cpp}`: `LoadLibrary` + the C interface), so nothing changes for users who never select it, and the LGPL library can be replaced.
- `midi.out = "mt32"` + `midi.mt32Roms` (folder; every file is offered to `mt32emu_add_rom_file`, which identifies the ROMs by content). The ACIA's MIDI bytes go through `MidiStreamParser` into `mt32emu_play_msg` / `mt32emu_play_sysex`; each audio drain renders the same number of 48 kHz frames (`mt32emu_render_bit16s`, Munt's own resampler) and adds them to the YM/DMA mix before the master volume.
- Verified without ROMs: the DLL builds for ARM64, loads, the synthesizer context is created and the "missing ROMs" message is shown. Sound with real ROMs is pending the user's ROM files (not distributed with WST). Profiles page: `mt32` suggestion and the ROM folder field.
- Checked with the user's ROMs (`D:\ATARI\ATARI\MT-32\roms`: CM-32L and MT-32 control/PCM, 5 files recognised): the synthesizer opens and `WST_MT32_TEST=1` (a developer hook: a C major chord on MIDI channel 2, which is MT-32 part 1; channel 1 is unassigned on an MT-32) produces audio in the worker's WAV capture (peak 13601), silent without the chord.
- **MT-32 verified with NuScummVM 0.6.0 (Monkey Island 1)**: with `midi.out = "mt32"` and the CM-32L/MT-32 ROMs, the game's "Roland MT32" device plays its music correctly through Munt (user-tested: sounds right, no drops).
- CI, third failure (log of run 52982519749): vcpkg and the EmuTOS images now pass, but `third_party/moira` was empty (`actions/checkout` does not fetch submodules) so CMake stopped at `add_subdirectory(third_party/moira/Moira)`. The workflow now runs `git submodule update --init third_party/moira` (only the CPU core; esp32ste is a reference). The vcpkg build took 46 minutes and was lost because `actions/cache` only saves when the whole job succeeds: restore and save are now separate steps and the save runs `if: always()` right after Configure.

## Library (stage 1: categories, scan, grid, launch)

- `src/core/library.{h,cpp}`: `libraryTitle` (readable title from a dump name), `libraryKey` (grouping), `libraryScan` (recursive, depth 10, ZIPs read through their central directory only: `zipListFile` reads the end of the file, not the whole archive), JSON load/save. Test `testLibrary` (phase_g): titles of real dump names, grouping and natural order, programs flag, stable ids, save/load.
- Tray: `/api/library` (+ `status`, `entry`, `categories` (PUT), `scan` (background thread), `launch` (only files found by the scan; starts `worker.exe <file>`)), a "Games & software" page (category list, filter, cover-less cards with initials, details, category editor with folder pickers). phase_m checks the endpoints. Real collection: 7939 files, 706 titles in about 2 s.
- Not yet: cover art, descriptions, screenshots, videos (ScreenScraper, stage 2).

## Library: scan progress, cancel and resume

- `libraryScan` now works in two phases: listing the folders (count of files seen) and analysing the candidates (done / total, which gives the percentage). It checks a cancel flag in both and returns false, leaving the previous entries untouched, when cancelled.
- ZIP analysis (the only step that reads file contents) is cached in `<config>/library/scancache.json` keyed by path with size and modification time, saved every ~2 s and on cancel. A cancelled or interrupted scan therefore resumes where it was: starting the scan again re-uses the cache.
- `library.json` carries `scanComplete`; it is set to false when a scan starts and to true only when it finishes, so a scan interrupted by closing the tray is also offered for resuming.
- API: `POST /api/library/cancel`; `GET /api/library/status` returns `scanning, canceling, phase, total, done, complete, entries`; `GET /api/library` returns `complete`.
- UI: progress bar and text ("Analysing 120 of 700 (17 %)"), Cancel button while scanning, and "Resume scan" when the last scan did not finish. Scans never block the page.
- Rule for the next stage (ScreenScraper art/metadata): same requirements — asynchronous, with progress, cancellable and resumable.

## Library stage 2: ScreenScraper (cover art, info, screenshots)

- New `src/core/scraper.{h,cpp}`: URL building, response parsing (`jeuInfos`, `jeuRecherche`, quota in `ssuser`), title matching (exact key, or the part before a subtitle, or a prefix within 75 %), and the `Scraper` engine: one request at a time, pause between requests, per-day counters (ScreenScraper's day = UTC+1), stop at 90 % of requests / 80 % of "not found" answers, 430/431 block the rest of the day (persisted), 429 and network errors are retried a few times, login/closed-API errors stop with a message that never contains credentials. State in `scrape.json`, media per title; a title already answered is never asked again; the run is cancellable and resumes where it stopped (media downloaded one by one, `.none` markers for media the game does not have).
- HTTP is supplied by the caller (`HttpGetFn`): `src/tray/scraper_win.cpp` uses WinHTTP (TLS, redirects, timeouts) and DPAPI for the stored password. API: `GET /api/scraper`, `PUT /api/scraper/account`, `POST /api/scraper/test|start|cancel`, `GET /api/library/media?id=&k=cover|ss|title`; entries carry `m` (has cover) and the details panel shows cover, info and screenshots.
- Identity of the program: `scraper-dev.cmake` (git-ignored) or `WST_SS_DEVID`/`WST_SS_DEVPASSWORD` (CI secrets) become a generated header; media URLs returned by the API contain the credentials, so they are never stored: only type/region/format are kept and the URL is rebuilt.
- Verified against the real API with a handful of titles (box art and screenshots downloaded, "not found" remembered, retry works); unit tests use a canned server (found by file name, found by search, not found, quota 430 persisted across restarts and resumed next day, margin stop, cancel, login refusal).
- CI: the 1 h 8 min failure of run 52993188228 was not Ninja (that message was a consequence): `libslirp` could not be built because the GitLab archive tarball downloaded by the vcpkg port no longer had the expected SHA-512. `vcpkg-overlays/libslirp` replaces it with a git checkout of the same commit (v4.9.0), used by the `ci-release` preset (`VCPKG_OVERLAY_PORTS`); verified locally with vcpkg.

## CI: wst_phase_l failed on the runner (IPC client race)

- Run 53012351114 built everything (libslirp overlay and Munt included) and passed 15 of 16 tests; `wst_phase_l` failed on every retry at the first `reset` after `info`.
- Cause: the control-pipe server creates its next pipe instance only after it has answered the previous client, so for a moment no instance exists and `WaitNamedPipe` fails at once (it does not wait for an instance that does not exist yet). Slow machines hit that window every time; on the development machine it was the "known flaky" test.
- Fix in `ipc::request`: try `CreateFile` until the timeout, waiting on `ERROR_PIPE_BUSY` and sleeping briefly on `ERROR_FILE_NOT_FOUND`. A request to a pid with no pipe still returns empty (after the timeout).

## Library: games inside a hard-disk image (PPERA)

- `src/core/image_games.{h,cpp}`: reads `GAMELIST.TXT` of the first partition (Atari character set → UTF-8; drive letter → partition), `AKAGAMS.TXT` (other names), the starters of each folder, and extracts a folder recursively out of the image. The library indexes an image given as a category folder (2898 games of the user's `JUAU2.img` in 0.5 s; 2867 titles after merging same-name games). Unit test builds a small image with a game list, an alternative-names file and sub folders (`wst_phase_g`); `wst_fatimg games|gamesizes <image>` are developer commands.
- Worker: `image|part:/dir|STARTER` extracts the folder into `<config>/imgcache` and runs the starter. Verified with TOS 1.62 UK on the user's image: "3D Galax" (small: floppy pack) and "1st Division Manager" (larger than 720K: GEMDOS bridge) reach the game's own starter screen.
- Found while doing it: under TOS 1.62 a program that does not fit the 720K pack stayed at the desktop, because the bridge only answered `EMUDESK.INF` (EmuTOS) and TOS 1.x asks for `DESKTOP.INF`; now both are answered. A generated AHDI hard-disk image was tried first and does not work: TOS 1.x has no partition driver of its own (the PPERA image carries one in its boot sector).
- Crash found and fixed: titles in the Atari character set made `json::dump` throw (invalid UTF-8) in the scan thread, which ended the program. Titles are converted to UTF-8, JSON output replaces invalid bytes, and the scan and lookup threads catch exceptions.
- Library entries carry `alts` and `notes`; categories carry `profile`; ScreenScraper searches also try the alternative names, and does not ask for a file name for a game that lives in an image.

## Library: renaming a category no longer loses the fetched art (user report)

- Cause: a title's art folder and its "looked up" record were named after the **entry id** (category + title). Renaming "Games" to "Games PPERA" changed every id: the covers disappeared from the page, a running lookup kept writing under the old names and the next one started again, leaving the old folders as dead weight.
- Now the art is keyed by the **title alone** (`libraryMediaId`): it survives renames and moves of categories, and the same game in two categories shares its art. The entry id (category + title) is still what the page and the launch use.
- Renames: the category editor sends the original name (`orig`), the server keeps the titles of a renamed category (new category and ids, no rescan needed) instead of dropping them.
- Recovery: `Scraper::migrateLegacy` moves art stored under the old category-based names to the new ones (it tries the current category names, their words and word prefixes as the old name; run when the library page loads and before a lookup). Checked on a copy of the user's real data: 45 covers came back and nothing was asked again.
- Clean-up: "Clean up unused art" (`POST /api/scraper/cleanup`) deletes the art and records of titles that are no longer in the library and reports how many folders / MB were freed (on that copy: 19 folders, 3.5 MB).
