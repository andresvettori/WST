# Architecture

- `stexec` resolves a target and profile and starts a Worker.
- `worker` owns one SDL host, one emulated machine and one native window.
- Core CPU/chipset code will be isolated from SDL and from host filesystem code.
- The emulator CPU produces an Atari framebuffer; SDL uploads it once per frame.

## Hito 2A: bus ST minimo

El adaptador `StMachine` usa Moira 68000 y mantiene:

- 1 MB de RAM ST.
- ROM 192K EmuTOS mapeada en `$FC0000`.
- espejo de los primeros 8 bytes de ROM en `$000000-$000007`.
- puerto de cartucho `$FA0000-$FBFFFF` como ROM abierta (`$FF`).
- puerto I/O `$FF8000-$FFFEFF` como latch de 32 KB.
- `BusError` para regiones no decodificadas/minimo top I/O.

El smoke `wst_core_smoke` carga una ROM, resetea Moira y ejecuta instrucciones.
Registra PC/opcode y las primeras accesos MMIO/regiones no mapeadas.

Limitaciones actuales:

- I/O no implementa Shifter/MFP/Glue/MMU/ACIA; el rango I/O es solo un latch.
- No hay wait states ni timing de periféricos.
- El bucle observable puede ser STOP/WAIT o una ruta de chipset no implementado;
  no se considera boot funcional todavía.
- ASE fue usado como referencia arquitectonica; su licencia GPLv3 no autoriza copiar
  codigo a WST sin revisar compatibilidad/licencia. WST debe implementar el bus
  independientemente y documentar fuentes de referencia.

## Compatibilidad inicial ST/STE

- ST 192K EmuTOS se mapea en `$FC0000`.
- STE 256K EmuTOS se mapea en `$E00000`.
- La ventana ST `$FC0000-$FEFFFF` queda decodificada como abierta en perfiles 256K.
- La seleccion de base ROM se deriva del tamano cargado.
- El perfil STE inicial usa `etos256uk.img` y aun no incluye el conjunto completo
  de hardware STE (DMA sound, Shifter STE, DMA pads, NVRAM/RTC segun perfil).
- STE no debe considerarse compatible de forma completa hasta cubrir esas areas
  y validar contra EmuTOS/programas STE.

## Smoke timing 68000 + GLUE/MFP

Una primera integracion del reloj de Moira alimenta MFP y un scheduler PAL
aproximado de lineas. Smoke ARM64 con EmuTOS 192K UK alcanza rutas nuevas:

- ST supera el bucle inicial de `$FC019C`;
- ST llega alrededor de `$FC602C` y despues espera en `$FCD042`;
- STE supera `$E001A4` y puede llegar a rutas cercanas a `$E13BE6`.
- Los siguientes MMIO observados incluyen DMA/FDC `$FF860F` y ACIA `$FFFCxx`.

Esto no es boot confirmado ni timing 1:1. Los proxima perifericos prioritarios
son ACIA/IKBD y DMA/FDC, seguidos por IRQ vector/acknowledge mas fiel.

## ACIA/DMA-FDC shells

Se agregaron respuestas iniciales para:

- ACIA 6850 keyboard/MIDI status TDRE y controles basicos.
- DMA/FDC status, sector count y registros de direccion/modo.

Estas capas son shells de arranque, no emulacion WD1772/floppy ni IKBD.
El smoke 30K STE muestra hardware adicional que no estaba cubierto:
I/O STE extendido, DMA sound, top I/O y mappings $FF8xxx/$FFFExx.

## Shifter STE y audio shells

Se agregaron offsets STE de Shifter/hscroll y shells de:

- DMA sound $FF8900-$FF8943.
- YM2149 $FF8800-$FF8802.

Son registros y estado inicial, no synthesis, DMA samples ni timing raster.

## GLUE interrupt pulses

HBL/VBL se mantienen activos durante pulsos cortos entre instrucciones para
que Moira pueda ver IPL 2/4 en el limite de ejecucion. Esto es provisional:
acknowledgement/vector GLUE y duracion 1:1 aun no estan implementados.

## STE alias bus expansion

Se ampliaron respuestas abiertas para:

- ACIA aliases $FFFC00-$FFFC3F.
- DMA density $FF860E/$FF860F.
- rangos STE $FF8C00-$FF8FFF y $FF9200-$FF93FF.

Esto reduce errores de direccion no mapeada, pero no demuestra boot STE.

## Diagnostico de vectores

El smoke STE registra jumps a vectores; las ejecuciones iniciales incluyen
vectores 2/4/11 y probes de bus posteriores vector 2. Esto permite distinguir
instrucciones/ROM no soportadas de bus decoders incorrectos. El loop observado
en `$E13CA2` debe correlacionarse con IRQ/timing antes de cambiar el mapa.

## Estado actual (2026-12-22) — reemplaza las notas de "shells" anteriores

- `StMachine` (Moira 68000) con mapa de I/O por modelo (ST/STE): hardware
  ausente da BusError, no hay latch generico.
- GLUE: 313x512 ciclos, HBL/VBL latcheados hasta IACK, DE, Timer B por DE.
- MFP completo (timers A-D, GPIP, prioridades, EOI), ACIA+IKBD HLE, YM2149,
  DMA+WD1772 con `.ST`, Shifter ST/STE, STE DMA sound + Microwire, Blitter.
- Host: `worker` (SDL: video, teclado, raton, audio). `host_floppy` construye un
  floppy FAT12 desde una carpeta para ejecutar programas del host.
- Herramientas: `wst_frame_dump` (PNG headless, env `WST_HOSTDIR`, `WST_DBG`,
  `WST_DASM`, `WST_PEEK`), tests `wst_phase_*`.
- Referencias: esp32ste (MIT, en `third_party/`), Hatari; ASE solo arquitectura.
