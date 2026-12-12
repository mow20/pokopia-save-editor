# Plan de UI (inspirada en PKForge)

## Paleta (PKForge Chrome)

| Token | Hex | Uso |
|---|---|---|
| Deep | `#171B32` | fondo |
| Deck | `#1B2447` | barras, fila seleccionada |
| Well | `#041F46` | paneles y listas |
| Cyan | `#42BFE8` | acento, cifras, borde de selección |
| Ink | `#F4F8FF` | texto principal |
| Soft | `#A8BADC` | texto secundario |
| Dim | `#6E82A8` | texto deshabilitado |
| Warn / Good / Bad | `#FFB45A` / `#7CE08A` / `#F07474` | estados |

Tipografía: fuente compartida de la consola (`plGetSharedFontByType`,
`PlSharedFontType_Standard`) vía SDL2_ttf, como KaiDump; así los acentos y el
castellano salen sin empaquetar TTF.

## Estructura de pantallas

1. **Navegador de carpetas**
   - Ruta actual en una barra `Well`.
   - Lista de directorios; `..` arriba.
   - Marca verde “save de Pokopia” si la carpeta tiene `G00/CMNDAT.BIN` + `S00`.
   - `A` entra, `B` sube, `X` abre la carpeta actual, `+` sale.
2. **Editor**
   - Cabecera: jugador · versión · ruta.
   - Pestañas `Monedas` / `Inventario` / `Jugador` / `Backups` (`ZL`/`ZR`).
   - Monedas: valor grande en cyan; `Izq/Der` ±100, `X` +1.000, `Y` -1.000,
     `R` +10.000. Límite duro 9.999.999.
   - Inventario: 130 filas; `id`, nombre (español, fallback inglés) y `xN`.
     Las 120 ranuras principales (`0`–`119`) y las 10 de la barra secundaria
     (`B1`–`B10`, fondo más oscuro) van separadas por una línea cyan, como el
     selector “Main inventory / Secondary bar” de PokoHex.
     `Arriba/Abajo` mueve, `L/R` salta 10, `Izq/Der` ajusta la cantidad,
     `X` pone 99, `Y` vacía la ranura.
   - Backups: último backup completo (nombre, tamaño, fecha), número de
     backups, total ocupado y espacio libre de la SD (ámbar si queda menos de
     ~3× el save). Lista ZIP completos y `CMNDAT-*.BIN`, del más nuevo al más
     viejo. `A` restaura (diálogo: `A` confirma, `B` cancela), `X` crea un
     backup completo, `Y` refresca.
   - `+` guarda con backup y verificación (panel “Guardando y verificando…”);
     `B` vuelve (doble `B` si hay cambios). Errores y resultados de
     restauración en un modal persistente (“Aviso” rojo / “Hecho” verde).
3. **Barra de pistas** inferior con los botones de la pantalla, como PKForge.

## Fase 2 (base hecha)

- ✅ **Selector de objeto**: lista de 4.600 IDs con buscador (teclado del
  sistema), filtro por nombre o número y conmutador “solo con nombre”. Al elegir
  un ID nuevo se marca `ObtainedItems[id] = 0x43` (offset `0x402ED9` en 2.0.1)
  para que aparezca en la colección, como PokoHex.
- ✅ **Monedas exactas**: teclado numérico (`A`) además de los presets.
- ✅ **Nombre del jugador**: teclado del sistema, máx. 24 bytes UTF-8, actualiza
  las 9 copias que coincidan con el nombre actual; rechaza nombres sin NUL o
  UTF-8 inválido.
- **Backup completo**: `-` comprime G00/B00/S00 en
  `sdmc:/switch/PokoEdit/backups/save-<fecha>.zip` y verifica el CRC de cada
  entrada; el log queda en `sdmc:/switch/PokoEdit/PokoEdit.log`.
- **Pintura**: bytes 13..30 del `raw` (colores/patrón), con el catálogo de
  `ItemPaintInfo` de PokoHex.
- ✅ **Táctil** (0.3.0, sin probar en consola): tocar fila para seleccionar,
  doble toque (o tocar la fila ya seleccionada) para abrir, deslizar para
  desplazar, tocar pestañas y pistas del pie.

## Fase 3 (opcional)

- Catálogo (Pokédex/hábitats/recetas) y flags de progreso: offsets ya conocidos
  en [SAVE-FORMAT.md](SAVE-FORMAT.md). Requiere tablas de nombres de PokoHex.
- Fotos (`SCSHDAT.BIN`): formato documentado en el issue #10 de PokoHex
  (cabecera 0x40, tabla de tamaños, JPEG de 256.000 B por ranura).

## Riesgos de UI

- **No escribir con el juego abierto**: el port guarda al salir y puede
  sobrescribir el fichero. La app avisa en la barra de estado.
- **Versión 3.0.0** (9-12-2026): si cambia el layout, el editor debe rechazar
  la escritura; hoy solo acepta `0x02000046` (1.0.4) y `0x0200017D` (2.0.1).

## 0.3.0 (UI/UX)

Hecho (lógica en `src/ui_state.cpp`, tests en `tests/ui_test.cpp`):

- Auto-repeat (300 ms de retardo, 75 ms de ritmo, 30 ms tras 1,5 s) en
  cruceta/stick y `L/R`; los botones de acción (`A`, `B`, `X`, `Y`, `+`, `−`)
  no repiten. Tras el teclado del sistema o una operación larga se ignora el
  botón que siga pulsado hasta soltarlo.
- Cursor circular solo con pulsación, páginas con `L/R`, scroll por arrastre.
- Pistas como chips (tecla + texto) que también son botones táctiles; línea de
  estado con color por nivel; recorte con “…” por ancho real y wrap por
  palabras sin partir UTF-8.
- Inventario: filtro por texto/ID/ranura y por ocupadas/vacías; menú por
  ranura con “deshacer cambios de la ranura” (restaura los 5 bytes cargados).
- Selector: búsqueda sin acentos, varias palabras, `#ID`, orden (ID exacto,
  nombre que empieza, resto), `B` borra la búsqueda.
- Diff legible antes de guardar e indicador de cambios en cabecera y pestañas.
- Backups: estado por fila desde el manifiesto (sin verificar el ZIP), panel
  de detalle, confirmación de restauración con todas las rutas y scroll.
  Desde 0.6.0 no hay diálogo de journal: la confirmación del ZIP explica los
  dos renombrados de carpeta y un journal de 0.4/0.5 deja la carpeta
  bloqueada con un aviso fijo. Desde 0.7.0 el resultado lo decide
  `ui::restore_report` (puro, con tests): verde solo si está verificado y
  recarga; «sustituido sin verificar» siempre en rojo, con la ruta de `-old`
  y sin invitar a borrarla; ZIP parcial con aviso de zonas.
- Táctil (0.7.0): `TouchTracker::cancel` anula el contacto en curso al
  cambiar de pantalla o volver de una operación bloqueante; el dedo previo
  no confirma al soltarlo.
- `settings.ini`: `last_dir`, `confirm_save`, `touch`.
- Progreso: `zip_set_progress_hook` y `restore_set_progress_hook` (solo
  informativos, sin valor de retorno) alimentan el panel “trabajando…”.

## 0.4.0 (revisión 5)

Hecho (ver [revisión 5](REVIEW-5-ASTRA-2026-12-06.md#correcciones-040)):

- `InputGate`: al cambiar de pantalla, pestaña u overlay (también por un
  toque) los botones mantenidos no actúan hasta soltarlos.
- Doble toque solo sobre la misma pantalla, lista y fila (`row_tap_acts`).
- Táctil: activación única y no fatal; `touch=0` no la intenta; la de SDL
  pasa por `--wrap=hidInitializeTouchScreen`.
- Diff = escritura: `reconcile_diff` con `SaveFile::has_changes()`; `#ID` en
  ranuras que cambian de objeto; sin colección en 1.0.4.
- Selector: aviso de ID sin nombre dentro del panel; se desarma al moverse.
- Confirmación de restaurar: carpeta de destino y estado del `CMNDAT.BIN`
  actual; `X` obligatorio si no se puede identificar.
- Backups: «sin inventario» frente a «ZIP ilegible»/«manifiesto ilegible».
- `fit_text` sin `…` suelto; fallos de `swkbd` en estado y log.
- Rendimiento: vista de inventario y diff calculados una vez por fotograma;
  estado del navegador al refrescar; progreso limitado a 80 ms.

Pendiente:

- Probar en consola el táctil, los glifos (`→`, `×`, `−`…) de la fuente
  compartida y la fluidez con listas de 4.600 objetos.
- Categorías de objetos en el selector: los datos de PokoHex usados solo
  tienen nombres; harían falta tablas de categoría.
- Sonido/vibración: no se ha añadido (SDL audio no se inicializa).
- “Abrir carpeta de backups”: no hay gestor de ficheros; se muestra la ruta.
- `SaveFile::save` no tiene pasos intermedios: su panel es estático.
