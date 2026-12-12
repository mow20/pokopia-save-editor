# Revisión de Codex Astra 6.2 (2026-12-06)

Revisión de solo lectura del proyecto `pokopia-save-editor` (v0.1 con selector
de objetos). Modelo: `codex/gpt-6.2-astra`, reasoning `high`. Hilo:
`thread:delegated-task:...cd4cca98...`.

## Veredicto original

> “Corregir el guardado antes de usarlo con la partida real. La v0.1 se puede
> probar tal cual para arrancar, navegar y abrir una copia desechable del save.
> No usaría `+` sobre `sdmc:/nx2-relink/pokopia/save`.”

El fallo decisivo era que un error de `rename` podía dejar `G00` sin
`CMNDAT.BIN`, incluso sin backup válido. **Corregido en la misma sesión.**

## Hallazgos y estado

| # | Sev. | Hallazgo | Estado |
|---|---|---|---|
| 1 | Bloqueante | El reemplazo podía borrar `CMNDAT.BIN` si fallaba el `rename` | ✅ `.old` + promoción + restauración + recuperación al abrir |
| 2 | Bloqueante | Backup opcional si fallaba la lectura y nombre por segundo (colisión) | ✅ aborta, nombre único con sufijo, backup releído y comparado |
| 3 | Alta | Solo se verificaba en RAM; `fclose`/`fsync` sin comprobar | ✅ el `.tmp` se relee de la SD y se compara antes de promover; `fclose` comprobado; `fsync` best-effort |
| 4 | Alta | Abrir Monedas recortaba valores > 9.999.999 y marcaba dirty | ✅ solo actúa con input; cálculo en `int64_t` |
| 5 | Alta | Podía sobrescribir un save modificado desde que se abrió | ✅ huella FNV-1a del fichero al cargar; aborta si cambió |
| 6 | Alta | `B` + `+` simultáneos podían guardar lo descartado | ✅ una acción por fotograma; `+` tiene prioridad; el aviso se cierra al guardar |
| 7 | Media | Guardar sin cambios reescribía; ranura vacía marcaba dirty | ✅ compara payload y evita E/S; ranura vacía no edita |
| 8 | Media | Leía el fichero entero antes de validar la cabecera | ✅ lee 0x130 primero, valida y limita a 64 MB |
| 9 | Media | 1.0.4 ofrecía editar monedas que no existen | ✅ abre Inventario y muestra aviso en Monedas |
| 10 | Media | El test es un escritor Python paralelo, no el C++ real | ✅ `tests/host_test.cpp` compila `src/save.cpp` contra zlib (8 casos) |
| 11 | Baja | Nombre sin NUL/UTF-8 inválido y corte multibyte en pantalla | ✅ validación estricta; truncado UTF-8 seguro |
| 12 | Baja | Índice negativo en navegador con lista vacía; ayuda con `Esc` | ✅ selección a 0; ayuda corregida |
| 13 | Baja | RomFS/icono fuera de las dependencias del NRO; `romfsInit` ignorado | ✅ prerrequisitos en el Makefile y aviso si falla el montaje |
| 14 | Baja | Decimal del payload 2.0.1 incorrecto | ✅ 4.656.365 B (51.933 físicos / 51.643 activos) |

## Lo que confirmó a favor

- La construcción en RAM coincide con `PokoHex.Write()`: zlib nivel 9, cabecera
  original salvo `0x10`, longitud activa, crecimiento si hace falta y relleno a
  cero hasta la capacidad original si encoge.
- Offsets válidos para ambos layouts; lecturas little-endian sin accesos
  desalineados; cantidades conservan ID y bits de pintura; 0 limpia los 5 bytes.
- No hay ruta de escritura a NAND, `STGDAT`, `SCSHDAT` ni `B00`: el riesgo real
  es perder la partida del port, no un brick.
- El binario no enlaza `libkaihen`; el runtime de libounce monta `sdmc:` y los
  servicios antes de `main`. Queda sin verificar en hardware el render SDL2 y
  `swkbd` en la cadena v5.

## Pendiente antes de dar el visto bueno definitivo

1. Probar el NRO en consola con una **copia desechable** del save (SDL2,
   `swkbd` y render bajo v5).
2. Inyectar fallos reales de lectura, espacio y `rename` en los tests de host;
   hoy cubren camino feliz, rechazos y recuperación `.old`.
3. Decidir si la UI ofrece restauración desde un `.tmp` huérfano (hoy solo avisa
   y no lo usa).
