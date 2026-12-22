# ROMs y perfiles

Las imagenes EmuTOS estan bajo `roms/`, pero estan excluidas de Git mediante
`roms/*` con excepcion de `roms/README.md`. No se deben commitear ni redistribuir
sin revisar la licencia y el consentimiento aplicable.

## Variantes incluidas localmente

```text
roms/emutos-192k-1.4/
roms/emutos-256k-1.4/
roms/emutos-512k-1.4/
```

- 192K: ST/STf/Mega ST y 68000; segun el readme local no hace autodeteccion de
  hardware adicional.
- 256K: STE.
- 512K: TT.

La 192K PAL usada por el perfil ST actual es:

```text
roms/emutos-192k-1.4/etos192uk.img
```

Tamano observado: 196608 bytes.

Otras opciones 192K incluyen `etos192us.img` (ingles NTSC) y variantes PAL
por idioma/regiones.

## Perfil actual

`profiles/st-68000-default.toml` configura:

```text
cpu = "68000"
machine = "ST"
ram = "1M"
rom = "emutos"
rom_path = "../roms/emutos-192k-1.4/etos192uk.img"
rom_size = 196608
```

Las rutas relativas del perfil deben interpretarse respecto a la ubicacion del
perfil o resolverse en el codigo por una regla documentada antes de integrarlo
en runtime. No asumir que la ruta es relativa al working directory.

## Integracion futura

Antes de lanzar el Worker con una ROM:

1. Leer y validar el tamano declarado.
2. Identificar la variante/region mediante hash o manifest.
3. Verificar la compatibilidad CPU/machine.
4. Mapear la ROM al rango/reset 68000 esperado.
5. Tratar ROM ausente o tamano inesperado como error, no fallback silencioso.

## No incluidos

- hashes/manifestos definitivos no reemplazan una revision de licencias.
- las distribuciones locales bajo `roms/` no se versionan por `.gitignore`;
  solo `roms/README.md` permanece rastreado.
- no se incluyen ROMs TOS comerciales.
