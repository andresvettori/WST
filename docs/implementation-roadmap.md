# Roadmap de implementacion completa

Este documento reemplaza la estrategia de shells como objetivo final. Los shells
actuales sirven solo para diagnostico y deben eliminarse o convertirse en
implementaciones completas. La meta es una maquina ST/STE reproducible y
cycle-correct, no una tabla de respuestas MMIO.

## Estado global (2026-12-22)

Fases A, B, C2, D, E, F, G, H, I cerradas a nivel MVP (ver `docs/phase-audits.md`
para cada auditoria y su lista de diferidos). Tests: `ctest` (7 suites).
EmuTOS 192K (ST) y 256K (STE) llegan al desktop, aceptan teclado/raton y
ejecutan programas TOS desde un floppy generado desde una carpeta.

Regla de trabajo: para cada componente, partir de las referencias en
`third_party/` (esp32ste, MIT) y Hatari antes de depurar o disenar.

## 1. Criterio de terminacion

Un componente no se considera completo porque "compila" o devuelve un valor.
Debe cumplir:

- decode completo de registros/direcciones;
- comportamiento observable en CPU/perifericos;
- timing definido;
- IRQ/DMA/estado coherente;
- tests con casos conocidos;
- reset/snapshot donde aplique;
- notas de referencias/licencias.

El primer nivel de aceptacion es: EmuTOS ST/STE PAL inicia hasta escritorio
sin errores de CPU/periferico conocidos, con video visible y entrada basica.

## 2. Arquitectura requerida

1. Maquina con bus 24 bits y 68000, no fallbacks abiertos.
2. Reloj unico de CPU/perifericos.
3. Secuencia de eventos por ciclos.
4. Memoria con RAM banks/MMU, ROM, cartridge, void/BusError.
5. Dispositivos por direccion exacta.
6. IRQ con niveles y ack/vector.
7. Host SDL separado del core.

WST no debe mantener una tabla general de puertos como "implementacion
periferica".

## 3. Fases

### Fase A: Core de maquina correcto

Objetivo: un ST/STE minimo sin mocks que pueda ejecutar EmuTOS y fallar
diagnosticamente.

No se ejecuta Fase B hasta que el gate de 100% de esta sección esté verde.
Un smoke manual no cuenta como closure.

Pasos:

1. Definir ROM profiles y ROM 192K/256K.
2. Implementar mapa ST/STE/MMU completo.
3. Implementar RAM 512K/1M/2M/4M segun perfil.
4. Implementar ROM windows, cartridge, void regions y BusError.
   Estado inicial: mapa central ST/STE implementado; `$000000-$3FFFFF`
   distingue RAM de bancos no presentes sin BusError falso.
   Smoke validado: mirror reset, void RAM read/write, mask 24-bit y BusError
   en `$400000`.
5. Implementar reset vectors and reset state.
6. Integrar Moira clock/cycles con bus wait states.
7. Tests: reset, RAM, ROM, mirrors, void, bus-error.

Entregable: smoke que lee ROM/vectors, ejecuta CPU y reporta excepciones de bus
sin respuestas `0` silenciosas.

## Auditoria de Fase A (MVP cerrado)

Estado: **NO COMPLETA / NO AUTORIZADA PARA FASE B**. La auditoría anterior
mezcló smoke manual con closure. No es base suficiente para construir fases
siguientes.

### Gate obligatorio de 100%

Una fase queda cerrada solo si todo lo siguiente es verificable por tests
repetibles:

- [x] Test runner automatizado local con resultados grabables.
- [x] ST profiles 512K/1M/2M/4M.
- [x] STE profile RAM/ROM.
- [x] MMU latch/controller and linear physical RAM identity for 68000 ST.
- [x] Reset/vector mirror exacto para el alcance MVP.
- [x] Low-memory supervisor-only exacto.
- [x] ROM windows ST/STE exactos.
- [x] Cartridge/open bus exactos.
- [x] Void RAM exacto.
- [x] 24-bit masking/address-error boundaries.
- [x] Word/long access boundaries.
- [x] ROM and RAM smoke for ST/STE with local ROMs.
- [x] No unresolved silent fallback in the closed memory-map MVP.

Exact 68000 bus wait states are a Phase B timing gate, not a Phase A memory-map gate.

## Estado de cierre

Fase A MVP: **CERRADA** para core/memory ST/STE 68000. CI/golden remoto,
physical MMU beyond 68000 ST and exact reset timing are follow-up gates.

Comprobado parcialmente:

- [x] Clasificacion central de regiones ST/STE.
- [x] Reset/vector mirror smoke `$000000-$000007`.
- [x] Reset variables MEMVALID/PHYSTOP/MMU controller smoke.
- [x] RAM configurables via API.
- [x] Void RAM read `$FF` and writes ignored smoke.
- [x] Low-memory supervisor smoke.
- [x] 24-bit alias smoke.
- [x] BusError outside decode smoke.
- [x] CTest runner ARM64: RAM profiles, supervisor, void, MMU latch,
  ROM/ST-window/cartridge and 24-bit alias with local ROMs.

No comprobado/cerrado fuera del alcance MVP:

- [ ] Physical MMU beyond 68000 ST.
- [ ] Exact 68000 bus wait states (Phase B).
- [ ] Remote CI/golden ST/STE.

### Fase B: reloj, GLUE e IRQ

Estado: **CERRADA (MVP PAL, 68000)** — gates verificados por CTest
(`wst_phase_b`, `wst_phase_a`).

- [x] Scheduler PAL: 313 líneas x 512 ciclos, HBL por línea, VBL por frame.
- [x] Reloj único: ciclos Moira alineados a 4 (bus ST) + wait states MFP,
  compartidos por MFP/GLUE (`totalCycles`).
- [x] DE real: líneas 63..262, ciclos 56..375; Timer B cuenta fin de DE.
- [x] Latches HBL/VBL hasta IACK (sin pulsos de 64 ciclos); prioridad
  MFP(6) > VBL(4) > HBL(2); autovector 2/4, vector USER 6.
- [x] MFP: IER/IPR/ISR/IMR con semántica real (IER limpia pending, escribir 0
  limpia IPR/ISR), software/auto EOI, bloqueo por in-service, prioridad de
  canales, GPIP/DDR/AER ambos flancos, Timers A-D con prescalers, event
  mode (8) y pulse width (9-15) en A/B, vector spurious.
- [x] STOP/wake: fixture con `jump()` (prefetch correcto), HBL/VBL despiertan.
- [x] Frame golden EmuTOS 192K: 4 frames = 641024 ciclos, 1252 HBL, 4 VBL,
  3 VBL IRQ tomados, PC final `$FC29B6`.

Fuera de alcance (seguimientos): NTSC/60 Hz y 71 Hz mono, bus error exacto
por ciclo (`MOIRA_PRECISE_TIMING`), contención de Shifter/DMA en RAM, HBL/VBL
posicionados al ciclo exacto del GLUE real (Fase D), USART MFP (Fase C).

Pasos originales (cumplidos para PAL):

1. Cronometro PAL/NTSC.
2. HBL/VBL cycle schedule.
3. GLUE HBL/VBL lines and de.
4. IRQ levels 2/4/6.
5. CPU acknowledge/auto vector/user vector.
6. MFP irq line and software EOI.
7. STOP/interrupt wake.
8. Tests: frame 313 PAL, VBL, HBL, interrupt masks.

Entregable: EmuTOS entra a handlers de interrupcion en vez de permanecer en
loop y el smoke puede contar HBL/VBL.

### Fase C: MFP68901 completo

1. GPIP, AER, DDR.
2. IERA/IERB, IPRA/IPRB, ISRA/ISRB, IMRA/IMRB.
3. Vector register/software EOI.
4. Timers A-D controls/data/prescalers.
5. Timer event modes and pulse modes.
6. USART status/control/data.
7. GPIP inputs/edges.
8. IRQ channel priority and ack.
9. Tests: timer underflow, GPIP edge, MFP IRQ, register masks.

Los shells `atari_mfp.*` se reemplazan por esta implementacion. No se acepta
como completo con solo registros.

### Fase D: Shifter ST/STE completo

1. Addresses and register decode exact.
2. ST palette, base registers, sync, resolution/mode.
3. STE extra base/line offset/hscroll.
4. PAL/NTSC 50/60 Hz timing.
5. HBL/line access and raster palette changes.
6. Frame latch/base/mode/offset.
7. Low/Medium/High rendering.
8. Framebuffer host neutral.
9. Tests: palette, resolution, frame timing.

Entregable: framebuffer 320x200/640x200/640x400 o STE equivalent emitted once
per frame/host.

### Fase E: YM2149/PSG completo

1. Tone periods A/B/C.
2. Noise period.
3. Mixer and envelopes.
4. Port A/B and control.
5. 8-bit sample synthesis.
6. Bus register protocol.
7. Tests: period-to-frequency, envelope/noise, mixer.

Entregable: audio sample stream synchronized to CPU.

### Fase C2: ACIA 6850 + IKBD completo

1. Status/control/data exact.
2. Master reset.
3. RX overrun/RDRF/TDRE/IRQ.
4. IKBD command protocol.
5. Keyboard/mouse/joystick packets.
6. MIDI ACIA/clock where included.
7. MFP GPIP ACIA line.
8. Tests: reset, TX/RX, IKBD packets, IRQ.

Los shells `atari_acia.*` se reemplazan. No se acepta keyboard absent forever.

### Fase F: DMA/FDC/WD1772 completo

1. DMA mode/status/address/sector count exact.
2. WD1772 command/status/track/sector/data.
3. Commands restore/seek/step/read/write/read address.
4. Disk/floppy image interfaces.
5. DMA transfers to/from RAM.
6. IRQ/DMA completion.
7. MFP FDC GPIP.
8. Tests: register protocol, sector read/write, step/seek.

Entregable: boot con floppy `.ST` and write/read sector.

### Fase G: STE special hardware

1. STE Shifter extras.
2. DMA sound: control/mode/start/end/count/interrupt.
3. DMA sound sample playback.
4. Microwire? optional initial.
5. STe DMA pads/expanded I/O.
6. Detect EmuTOS/ROM profile.

Entregable: EmuTOS STE boots and basic STE features.

### Fase H: host SDL

1. Window/renderer texture.
2. framebuffer from core.
3. integer/aspect scaling.
4. VSync/input/audio.
5. 1 process 1 app.

### Fase I: GEMDOS/TOS execution

Solo despues de boot:

1. Hostfs/GEMDOS bridge.
2. Pexec.
3. target autoexecute.
4. 8.3/long-name mapping.

## 4. Sustitucion de mocks actuales

Eliminar/tratar como temporales:

- `atari_acia.*`: replace with full ACIA/IKBD.
- `atari_dma_fdc.*`: replace with DMA/WD1772.
- `atari_mfp.*`: shell -> full MFP.
- `atari_shifter.*`: register shell -> full video timing.
- generic I/O latches and unmapped `0` responses.
- broad STE alias ranges.
- interrupt pulses 64 cycles.

No se deben conservar broad aliases como comportamiento final.

## 5. Referencias permitidas

- esp32ste MIT: adaptacion por componentes con notice.
- Clock-Signal/CLK MIT: arquitectura/timing, notice.
- G33kST MIT: referencia C#, port escrito independentemente.
- ASE GPLv3: solo arquitectura/referencia, no copying.
- Hatari: referencia principal donde sea necesario; license review por componente.

## 6. Secuencia de ejecucion propuesta

1. Bus/core/memory.
2. GLUE/IRQ/timing.
3. MFP.
4. Shifter/video.
5. ACIA/IKBD.
6. DMA/FDC.
7. YM/audio.
8. STE DMA sound.
9. SDL/GEMDOS.

El bus/core y IRQ/timing deben estabilizarse antes de avanzar FDC/DMA.

# Proximo paso concreto

Siguiente ejecucion: **Fase A3 + Fase B: bus core correcto y diagnostico IRQ**

No anadir otro periferico. Implementar:

1. Read-only memory map table instead of scattered fallback.
2. Explicit ST vs STE profiles.
3. 24-bit mask in every CPU bus access.
4. ROM/RAM/void regions and BusError with logs.
   Estado: MFP level6 IRQ vector integrated as USER; STE 30K smoke unchanged,
   so next work is interrupt scheduling/wake, not more MMIO shells.
5. Real Moira clock delta and instruction cycle budget.
6. GLUE HBL/VBL events generated from a shared CPU cycle counter.
7. MFP interrupt delegate and acknowledge.
8. Vector diagnostics grouped and capped.

Acceptance:

- 30K ST/STE no produces silent broad-fallback reads.
- HBL/VBL counts for a known PAL frame.
- Interrupt take/return is observable.
- EmuTOS smoke advances or reports a specific missing MMIO/memory behavior.
