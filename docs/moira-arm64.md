# Moira, ARM64/MSVC y submodulo

## Resumen del problema

Moira incluye una funcion interna llamada `move16`. El encabezado MSVC ARM64
`arm64_neon.h` define una macro homonima:

```text
#define move16(...) neon_inse16(...)
```

Al compilar Moira con ARM64 MSVC, las declaraciones/llamadas a la funcion fueron
preprocesadas como intentos de invocacion de la macro, causando errores en
`MoiraInit.h` y `MoiraExec_cpp.h`.

## Cambio aplicado

Se renombro la funcion interna de bloque:

- Antes: `Moira::move16(...)`.
- Ahora: `Moira::move16Block(...)`.

Archivos modificados:

- `Moira/MoiraInit.h`.
- `Moira/MoiraExec_cpp.h`.

Todos los usos internos de `move16<C>` fueron cambiados a
`move16Block<C>`.

Este cambio no altera la semantica conocida de MOVE16; evita una colision de
namespace con una macro ARM64 del compilador.

## Identificadores preservados

- Commit upstream/base observado: `990e3d574a12bfed5d8c8a7868ca9afb371a2824`.
- Commit interno/local del arreglo: `e6ef67fabfcde791f562936f723499a05797e844`.
- Etiqueta descriptiva del submodulo al escribir esta documentacion:
  `v0.1-1048-ge6ef67f`.
- Parche portable del padre:
  [patches/moira-arm64-msvc.patch](../patches/moira-arm64-msvc.patch).
- Commit padre que registra el submodulo:
  `21dee8d`.
- Commit padre que agrega el parche:
  `04d22db`.

El commit `e6ef67f` esta publicado en el fork
https://github.com/andresvettori/Moira en la rama `arm64-msvc-move16`.

## Estado del submodulo

Verificar:

```powershell
cd C:\Projects\Me\WST
git submodule status
git -C third_party/moira status --short
git -C third_party/moira rev-parse HEAD
git ls-tree HEAD third_party/moira
```

El ultimo SHA mostrado por ambos debe ser:

```text
e6ef67fabfcde791f562936f723499a05797e844
```

El submodulo debe estar limpio.

## Ruta publicada

- Fork: https://github.com/andresvettori/Moira
- Rama: `arm64-msvc-move16`
- Commit publicado: `e6ef67fabfcde791f562936f723499a05797e844`
- `.gitmodules` del padre apunta al fork.
- Pull request upstream: https://github.com/dirkwhoffmann/Moira/pull/68
- Estado al abrirlo: `OPEN`, `MERGEABLE`.

Para actualizar una clonacion:

```powershell
git submodule sync --recursive
git submodule update --init --recursive
```

## Recuperacion con el parche portable

Si el submodulo no tiene el commit local y existe un checkout limpio basado en el
remoto upstream:

```powershell
cd C:\Projects\Me\WST
git submodule deinit -f -- third_party/moira
git clone https://github.com/dirkwhoffmann/Moira.git third_party/moira
cd third_party/moira
git checkout 990e3d574a12bfed5d8c8a7868ca9afb371a2824
git am --3way C:\Projects\Me\WST\patches\moira-arm64-msvc.patch
git rev-parse HEAD
cd C:\Projects\Me\WST
```

Nota: el directorio clonado manualmente ya no coincide automaticamente con el gitlink
padre hasta que se cree un commit en el fork/remoto y se actualice el puntero.
Para reproducibilidad del padre, publicar el commit y actualizar el submodulo es
la opcion preferida.

Alternativamente, aplicar el parche sin crear commit:

```powershell
cd C:\Projects\Me\WST\third_party\moira
git apply --check C:\Projects\Me\WST\patches\moira-arm64-msvc.patch
git apply C:\Projects\Me\WST\patches\moira-arm64-msvc.patch
```

Usar `git apply --check` primero. Si el upstream/base cambia y el parche no aplica,
no resolverlo a mano de forma automatica: comparar los dos archivos y aplicar el
rename de forma equivalente.

## Reaplicar el patch a otra revision

Si no coincide el contexto:

```powershell
cd C:\Projects\Me\WST\third_party\moira
git apply --reject --whitespace=fix C:\Projects\Me\WST\patches\moira-arm64-msvc.patch
git diff
```

Luego resolver manualmente los archivos `.rej`, verificar el diff y no eliminar
archivos rejectados sin revisar.

## Como comprobar que el patch fue aplicado

```powershell
Select-String -Path Moira\MoiraInit.h,Moira\MoiraExec_cpp.h -Pattern "move16Block|Moira::move16"
```

Debe aparecer `move16Block` en declaraciones e implementaciones/calls. Una busqueda
de `Moira::move16` no debe confundirse con la macro MSVC ARM64.

## Compilar Moira

Desde el entorno ARM64:

```cmd
cd /d C:\Projects\Me\WST
cmake --preset windows-msvc-debug
cmake --build build\windows-msvc-debug --target moira --parallel
```

Resultado esperado: `build\windows-msvc-debug\moira-build\moira.lib`.

## WST host changes (branch `wst-timing-cache-mmu`)

On top of the ARM64 fix, WST needs two small additions to Moira (the parent will not compile without them):

- `Cache::timingOnly` (+ `Cache::fresh()`): the instruction and data caches keep their tags and hit/miss timing, but a hit returns the longword currently in memory, so code never runs stale after DMA or stores to cached code. `StMachine::setCpu` turns it on.
- `MMU030::walking`: true while a page-table walk reads or writes descriptors. The 68030 walks tables as supervisor data, and the host uses the flag to avoid treating those accesses as user-mode accesses to the protected low memory.

Files: `Moira/Cache/Cache.{h,cpp}`, `Moira/MMU/MMU030.{h,cpp}`. The commit is on the `wst-timing-cache-mmu` branch of the fork, on top of `e6ef67f`, and the parent's submodule pointer records it. The same change is kept as a portable patch, `patches/moira-wst-cache-mmu.patch` (apply it after `moira-arm64-msvc.patch`):

```powershell
cd C:\Projects\Me\WST\third_party\moira
git apply --check C:\Projects\Me\WST\patches\moira-wst-cache-mmu.patch
git am --3way C:\Projects\Me\WST\patches\moira-wst-cache-mmu.patch
```

The commit must be pushed to the fork (`git -C third_party/moira push fork wst-timing-cache-mmu`) before another machine can run `git submodule update --init`.
