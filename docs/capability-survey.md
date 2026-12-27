# Barrido de capacidades: WST frente a Hatari, ASE y esp32ste

Fecha: 2026-12-27. Objetivo declarado: más RAM y TT-RAM, CPU 68020/030/040/060,
Mega ST/STE y TT (Falcon030 no es prioridad), y software serio (DTP: Calamus,
PageStream, NVDI, fuentes TrueType, SpeedoGDOS; CAD y CAD 3D; herramientas de
programación: GFA Basic, STOS, vasm), además de juegos. Material disponible:
imagen de disco duro de ~7 GB de PPERA, su iTOS 2.16, ROM de MagiC y MiNT.

Convención: **Sí** (implementado), **Parcial**, **No**. Lo marcado `sin verificar`
no se encontró en una fuente leída; no se completó de memoria.

## 1. Estado de WST hoy (verificado en el código)

| Área | Estado |
|---|---|
| CPU | Moira, 68000 cycle-exact. Moira incluye 68010, 68EC020/020, 68EC030/030, 68EC040/LC040/040, con **FPU, MMU (030/040) y cachés**, todos no cycle-exact salvo 68000/68010. No hay 68060. WST solo instancia el 68000. |
| Máquinas | ST y STE (el tamaño de la ROM decide el modelo; `machine.model` es informativo). No hay Mega ST/Mega STE ni TT. |
| ROM | EmuTOS 192K (ST) y 256K (STE). TOS 1.x/2.06 originales: no probados de forma sistemática. |
| RAM | Perfiles 512K/1M/2M/4M. Sin RAM extra por encima de 4 MB, sin TT-RAM, bus de 24 bits. |
| Vídeo | Shifter ST/STE con overscan arriba, abajo y a los lados (coincide con Hatari en SPOON y NextST Full). Sin modos TT (320x480, 640x480, 1280x960), sin 71 Hz/líneas de 224 ciclos. |
| Discos | Disquetes `.st` y `.msa`, puente GEMDOS a carpetas del host con overlay. **Sin imágenes de disco duro** (ACSI, SCSI, IDE). Sin STX/IPF/HFE. |
| Periféricos | MFP, ACIA/IKBD, YM2149, DMA/FDC, blitter, DMA de sonido STE y joypads STE. Sin MIDI, RS-232, impresora, RTC (Mega STE/TT), SCC, SCSI NCR5380, VME/SCU. |
| Herramientas | Sin snapshots ni depurador. Capturas de fotogramas por herramienta de diagnóstico. |
| Perfiles | Capas JSON (global, tipo, programa, carpeta, línea de comandos). Elegidas por el host antes de arrancar. |

## 2. Comparación con las referencias

| Capacidad | WST | Hatari | ASE | esp32ste |
|---|---|---|---|---|
| ST / STE | Sí | Sí | Sí | Sí |
| Mega ST / Mega STE | No | Sí | Mega ST sí; Mega STE no indicado en el README | Mega STE sí (16 MHz, registros de control; sin segundo serie, RTC, VME ni timing de caché) |
| TT | No | Sí (experimental según fuentes secundarias) | No | No |
| Falcon | No (fuera de alcance) | Sí | No | No |
| CPU | 68000 | 68000 a 68060 (060 experimental), caché de datos, cycle-exact configurable | 68000 (Moira) | 68000 (Musashi) |
| FPU | No | 68881/68882, interna, softfloat | No | No |
| MMU | No | Sí (030+) | No | No |
| RAM ST | hasta 4 MB | 0,5 a 14 MiB | hasta 4 MB (sin verificar) | hasta 4 MB |
| TT-RAM | No | hasta 1024 MiB en pasos de 4 | No | No |
| Direccionamiento 24/32 bits | solo 24 | configurable (`--addr24`) | 24 | 24 |
| TOS soportados | EmuTOS; TOS 1.x/2.06 sin catálogo | ST 1.00/1.02/1.04/2.06, STE 1.06/1.62/2.05/2.06, Mega STE 2.05/2.06, TT 3.05/3.06, Falcon 4.xx, EmuTOS | TOS 1.00 a 1.0x y más (README), EmuTOS 1.4 incluido | TOS 1.00 a 2.06 |
| Disquetes | `.st`, `.msa` | `.st`, `.dim`, `.msa`, `.stx`, `.ipf`/`.ctr` (con CAPS), zip/gzip | ST, MSA y otros (sin verificar) | `.st` y similares |
| Disco duro | solo carpeta del host (GEMDOS) | Carpeta GEMDOS, ACSI, SCSI (TT/Falcon, requiere 68020+), IDE (necesita TOS 2.06 o EmuTOS), particiones DOS y Atari (GEM/BGM/F32) | ACSI con imagen y driver propio (`Acsi.cs`, `AtariHdImage.cs`) | ACSI con imágenes, microSD como C: |
| MIDI | No | Sí | Sí (MT-32 integrado, Munt) | No |
| Serie / SCC / impresora | No | Sí | null modem y MIDI entre dos ST | No |
| RTC | No | Sí | sin verificar | no (Mega STE: no) |
| Snapshots | No | Sí | Sí, más "time warp" | no indicado |
| Depurador | No | Sí (potente, con perfilador) | Sí, con explorador de bitmaps | no indicado |
| Red / netplay | No | No (SLIP/NetUSBee en otros) | Sí (netplay y enlace de dos ST) | WiFi para carga |
| Captura de vídeo/sonido | solo diagnóstico | Sí (AVI, YM, WAV) | sin verificar | no |

## 3. Requisitos del software que te interesa (con lo que se pudo confirmar)

Fuente principal: documentación de compatibilidad de Hatari y páginas de
Calamus, AtariUpToDate y Atarimania. **Cobertura parcial**: casi todo lo de CPU, TOS
y dongles no apareció en fuentes legibles.

| Programa | Lo confirmado | Sin verificar |
|---|---|---|
| Calamus SL (demo 1991) | ≥ 2 MB RAM ST; mínimo 640x400; "agradable con TT medio/alto y modos VDI grandes" (nota de Hatari) | CPU, TOS, dongle |
| Calamus Lite / SL2000 y posteriores | ≥ 8 MB, ≥ 800x600, necesita GDOS (o un EmuTOS antiguo sin stubs de GDOS) | CPU, dongle |
| Calamus SL actual | "compatible con TOS"; las máquinas TT/Falcon/Hades/Milan y emuladores (MagiC PC) se recomiendan "con restricciones" | RAM en Atari, dongle |
| PageStream (Atari 2.0 y 2.2) | ≥ 1 MB, "más feliz con 4 MB" | CPU, TOS, vídeo |
| NVDI 5.03 | Compatible con ST, STE, TT, Falcon, CT60, Hades, Milan y FireBee; tipos Type 1, TrueType y Speedo; no mezclar con otro GDOS | RAM, CPU, versiones 2 a 4 |
| SpeedoGDOS 5.7 | Type 1, TrueType y Speedo; conflicto con NVDI 5 | RAM, TOS, CPU |
| CAD-3D 1.0 / Cyber Studio | 0,5 MB (1.0), 1 MB (2.0); color o mono, medio o alto | CPU, TOS |
| DynaCADD | 1 MB; "soporta FPU" y monitor de 19" | si exige FPU, dongle |
| GFA BASIC 3.6TT | Corre con TOS 2.06; el compilador puede apuntar a TT-RAM o ST-RAM; en Hatari, compilar mejor desde imagen de disco que desde GEMDOS HD | RAM, 3.7 |
| STOS / Maestro | Parte de las demos y juegos hechos con STOS no funcionan con EmuTOS: usar TOS real | todo lo demás |
| Devpac, Pure C | Hubo errores de Hatari con GEMDOS HD (resueltos, v1.7 y v1.4) | requisitos |
| vasm, Lattice, Turbo C, GCC, Aztec/HiSoft | no investigado | todo |

Conclusiones que sí se sostienen:
- Para DTP serio hacen falta **más de 4 MB de RAM** (Calamus Lite pide ≥ 8 MB) y
  **resoluciones mayores que 640x400**. Lo primero exige RAM ST > 4 MB o TT-RAM; lo segundo,
  modos TT (320x480, 640x480, 1280x960) o un framebuffer VDI de tarjeta gráfica.
- Compilar con GFA y similares funciona mejor sobre imagen de disco que sobre carpeta del host,
  igual que en Hatari: **las imágenes de disco duro son prerrequisito de varias metas**.
- Ni Hatari ni las fuentes consultadas documentan Calamus, PageStream, NVDI o MagiC.
  Hace falta **probarlos nosotros** y construir un corpus propio (ver sección 5).

## 4. Tu material: iTOS, la imagen de PPERA, MagiC, MiNT y XBOOT

Fuentes: páginas de PP (atari.8bitchip.info, fuente única y propia del autor),
manual de Hatari, guía de FreeMiNT y la página de XBOOT III.

- **iTOS 2.16 (PP)**: descrito como "combo de GEMDOS 1.04i con AES/Desktop 2.06, para STE"; existe una
  versión para Mega STE. La base de GEMDOS (1.04i o 1.62) queda **sin resolver**: se verifica con
  las cadenas de versión de la ROM. Añade un sistema FAT16 real, hasta 30 particiones de hasta 1 GB
  (TOS estándar: 14 de 512 MB), con partidor integrado; cuenta atrás de 9 s al arrancar (Espacio la
  salta; Shift derecho bloquea AUTO; V activa "Virtual Floppy"). Soporte para ST, TT o 68030: **no indicado**.
- **Imágenes de PPERA**: crudas, con varias particiones, con driver de autoarranque propio (PP),
  pensadas para ST, STE, Mega ST/STE y TT con ACSI, adaptadores IDE, CF o SD. Escritas con DRIMUS.
  No hay fuente sobre una imagen de 7 GB (las documentadas son de 256 MB a 1 GB). **Hay que inspeccionar
  tu imagen** (tipo de tabla de particiones, particiones y driver). Muchos juegos asumen el driver de
  autoarranque y una disposición de memoria concreta, y a menudo un directorio `GAMEX` compartido en C:.
- **Límites de disco en Hatari**: particiones hasta 256 MiB con TOS 1.00/1.02, 512 MiB con TOS 1.04 a 3.06
  y 1 GB con TOS 4.0x; ACSI normalmente ≤ 1 GB; IDE necesita EmuTOS o TOS 2.06 para arrancar en clase ST.
  Una imagen de 7 GB requiere iTOS u otro driver (por ejemplo HDDRIVER; **no investigado**).
- **MagiC**: ROM en imágenes IMG; para Hatari se cambia el campo de versión (0620 a 0206) en el
  encabezado; la ROM original falla en Mega STE (las imágenes de 2022 funcionan); la variante en RAM
  (`MAGIC.RAM` desde C:) funciona en Mega STE. Tamaño de ROM y soporte TT/68030: **sin verificar**.
- **MiNT/FreeMiNT**: 68000 (`mint000.prg`) o 68030 (`mint030.prg`); mínimo 4 MB, recomendado ≥ 14 MB;
  se instala desde imagen de disco (sobrescribe GEMDOS, no se puede interceptar con GEMDOS HD).
  En Hatari, MiNT 030 con MMU y 32 bits arrancó mal bajo TT en una versión probada y bien bajo Falcon.
- **XBOOT III**: programa de la carpeta AUTO con menú para activar o desactivar AUTO, ACC y CPX, guardar
  "sets" con nombre, ordenar la ejecución, fijar fecha y hora, y generar `DESKTOP.INF`/`ASSIGN.SYS`.
  Corre dentro de la máquina emulada sin cambios (ST, STE y TT, ≥ 640x200). Formato en disco y mecanismo de
  reinicio: **sin verificar** (hay que leer su manual).
- **Perfiles frente a XBOOT**: no son excluyentes. Los perfiles de WST eligen **antes del arranque** la
  máquina, la ROM, la RAM y las unidades. Un "conjunto de arranque" por perfil (qué AUTO, ACC y archivos INF
  se montan) permitiría lo mismo que XBOOT sin tocar el disco, pero esa parte es **propuesta nuestra**, no algo documentado.

## 5. Plan propuesto

Orden por dependencias y por valor para tus metas. Cada hito se cierra con un caso de prueba
comparado con Hatari (misma metodología que en SPOON y NextST).

1. **Imágenes de disco duro** (ACSI primero, con particiones DOS y Atari). Prerrequisito de la imagen de
   PPERA, de GFA/compiladores sin las limitaciones de GEMDOS HD, de MiNT y de MagiC. Incluye inspeccionar
   tu imagen de 7 GB para fijar el alcance (IDE solo si el driver lo exige).
2. **TOS reales y RAM**: catálogo y arranque de TOS 1.04, 1.62, 2.06 e iTOS 2.16; RAM ST hasta 14 MB y
   Mega STE (16 MHz, RTC, registros de control). Comprobar `STRamSize` con y sin TT-RAM.
3. **Corpus de compatibilidad** (programas y demos con capturas de referencia tomadas en Hatari),
   que ya funciona como red de seguridad para los cambios de CPU y vídeo.
4. **CPU 68020/030/040 (y FPU, MMU) con Moira**: instanciar los modelos, direccionamiento de 32 bits,
   TT-RAM por encima de 16 MB. 68060 no existe en Moira: decidir después de ver el uso real.
5. **TT**: shifter TT (modos de color y alta resolución), segundo MFP, SCSI (NCR5380), SCC, SCU/VME mínimos.
6. **Software serio**: Calamus, PageStream, NVDI y SpeedoGDOS, CAD, GFA, STOS, vasm. Se prueban uno por uno y
   cada fallo queda como caso del corpus.
7. **Perfiles de arranque** (conjuntos de AUTO, ACC y archivos INF por perfil) y **snapshots y depurador**.

Riesgos: la CPU de los 020+ de Moira no es cycle-exact (igual que Hatari para esos modelos); un TT con
1 GB de TT-RAM exige una memoria mayor que la actual por proceso (hay que fijar un límite razonable);
la documentación de requisitos de DTP/CAD es débil, así que casi todo lo de la sección 3 hay que
descubrirlo ejecutando.

## 6. Datos que faltan (pedir al usuario)

- Ruta de la imagen de 7 GB, de la ROM de iTOS 2.16, de la de MagiC y de la de MiNT (solo lectura).
- Qué máquina querés como objetivo principal para DTP y CAD (TT 030 frente a Mega STE con aceleradora).
- Lista corta de programas reales a probar primero.
