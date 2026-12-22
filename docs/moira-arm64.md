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

El commit `e6ef67f` existe en el submodulo local y esta registrado por el padre,
pero no se confirmo publicado en `origin`/Moira. Por tanto, un checkout limpio
puede no poder resolverlo hasta que se publique en un fork/remoto o se cambie
la estrategia de pins.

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

## Ruta recomendada a largo plazo

1. Crear o usar un fork de Moira.
2. Subir `e6ef67f` y sus ancestros necesarios al fork.
3. Actualizar `.gitmodules` para apuntar al fork o, si el commit es aceptado upstream,
   mantener el remoto oficial.
4. Verificar con `git submodule update --init --recursive`.
5. Mantener el patch portable hasta que el fix forme parte del upstream o fork usado.

Hasta que el commit exista en el remoto, no confiar en que
`git clone --recurse-submodules` pueda recuperar el pin padre.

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
