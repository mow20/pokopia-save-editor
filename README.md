# PokoEdit — editor de saves de Pokémon Pokopia para Switch 2

NRO para editar el save de **Pokémon Pokopia** directamente en la microSD de la
consola, con una interfaz inspirada en PKForge (tema oscuro azul, lista + panel,
pistas de botones). Nace como alternativa nativa a
[PokoHex](https://github.com/berichan/PokoHex) (Windows/Web).

> **Repositorio público (solo código).** No se incluyen los datos derivados del
> juego (`romfs/data/`, `romfs/items/`) ni el clon de referencia de PokoHex.
> El proyecto compila y arranca sin ellos, pero el inventario muestra `#ID` y
> las pestañas que necesitan las tablas del juego quedan desactivadas. En
> [Datos del juego](#datos-del-juego-no-incluidos) se explica cómo generarlos
> desde tu propio dump. Las traducciones propias (`romfs/lang/en/`) sí están
> incluidas, y zlib se vendoriza en `tests/third_party/zlib` para los tests.

- **Lee y escribe** `G00/CMNDAT.BIN`: monedas de vida (Life Coins), inventario
  (130 ranuras) y nombre del jugador.
- **Inventario completo**: ver las 130 ranuras con nombre (ES/EN), separadas
  en 120 principales (`0`–`119`) y 10 de la barra secundaria (`B1`–`B10`),
  cambiar cantidades en **1..99** (`R3` pone 99; una cantidad superior ya
  guardada se conserva y se puede bajar), vaciar, **pintar** el objeto (colores
  y estampado, desde el menú de la ranura) y **añadir cualquier objeto** de los
  4.600 IDs de 2.0.1 o los **6.000 de 3.0.0** con un selector con buscador
  (teclado del sistema). Los nombres se extraen del archivo de idioma del
  propio juego (`tools/build_item_names.py`), así que los objetos de 3.0.0 y
  los ids antiguos que PokoHex dejaba sin nombre ya se listan; solo quedan como
  `#ID` los 2.080 ids que el archivo no nombra (DLC ausente del dump y huecos).
  Al añadirlo marca la colección (`ObtainedItems[id] = 0x43`) para
  que el juego lo liste; la app nunca escribe un id fuera del límite de la
  versión del save abierto.
- **Monedas**: pasos de ±100, ±1.000 y ±10.000 (mantener repite) y entrada
  exacta por teclado numérico, con validación (vacío, letras o negativos se
  rechazan; más de 9.999.999 se recorta y se avisa).
- **Jugador**: cambia el nombre (máx. 24 bytes UTF-8, sin caracteres de
  control), actualizando las copias que coincidían con el nombre **al abrir**
  el save. Volver al nombre original (Ash → Gary → Ash) no cuenta como cambio:
  no se escribe nada ni se hace backup.
- **Pestañas de PokoHex (0.8.0 / 0.9.0)**, sobre el payload **2.0.1 o 3.0.0** y
  sin tocar los mapas: **Habitantes** (amistad editable y conversación del
  nombre; puntos de agradecimiento, regalo y casa en solo lectura, con buscador
  y filtro por zona), **Habilidades** (movimientos, reacciones, anillo de 8 + 24
  huecos, Buceo, absorción de líquidos y mejoras de comida), **Catálogo**
  (Pokédex, hábitats, fabricación y cocina; completar una entrada, marcarla
  vista o descubierta, o toda la sección) y **Flags** (249 bits de función, con
  aviso la primera vez). Solo aparecen con un save **2.0.1 o 3.0.0** y las
  tablas del juego en `romfs:/data`; sin ellas quedan Monedas, Inventario,
  Jugador y Backups. El editor de mapas de PokoHex **no se ha portado a
  propósito**.
- **3.0.0 (0.9.0)**: layout nuevo de `CMNDAT.BIN` (payload `0x47BAA5`), **6.000
  ids de objeto** (nombres extraídos del archivo de idioma del juego; los 2.080
  que el archivo deja vacíos salen como `#ID`) y **255 reacciones**, con los **14 emotes nuevos** (ids
  117-130, nombres de movimiento) y los 10 clásicos 97-106 sacados del
  dump. Las tablas de pintura y catálogo siguen siendo las de 2.0.1: «completar
  toda la sección» alcanza solo las entradas que esas tablas conocen. La
  pestaña **Fotos también funciona en 3.0.0**: `SCSHDAT.BIN` cambia a
  `0x04000202` (dos bancos: 187 + 135 registros de 234 B, 26 B de entrada +
  208 B de decoración por foto; descriptores, pools, `RocketHouse` y buffers se
  preservan); reiniciar un reto borra sus
  entradas y su marca, sin tocar las fotos de álbum ni la decoración.
- **Limitaciones 3.0.0**: `B00/` se queda en 2.0.1 y la app no lo toca; si el
  juego cae en la copia B00 se pierden las ediciones de `G00`. Los nombres de
  flags, habitantes, catálogo y pintura son los de 2.0.1. La cabecera de 0x130
  bytes no es un checksum conocido (se conserva tal cual). Restaurar un
  `CMNDAT` 2.0.1 sobre un save 3.0.0 se permite con `X`, pero **no está probado
  en el juego**: haz copia antes. En Fotos, los marcos/filtros nuevos de 3.0.0
  no se listan (la tabla de nombres es la de 2.0.1) y un reto con datos de
  decoración en sus 208 B no se reinicia (se cancela entero). `CMNDAT` y
  `SCSHDAT` deben ser de la misma versión; si el rollback de fotos no puede
  recargar en memoria, hay que reabrir el save antes de guardar. La primera
  prueba en consola debería ser un cambio mínimo (monedas) sobre una copia
  desechable.
- **Fotos (0.8.0 / 0.9.0)**: la pestaña carga `G00/SCSHDAT.BIN` (48 MB en
  2.0.1, 82,7 MB en 3.0.0 descomprimido) solo al entrar. Reiniciar un reto borra sus fotos y su marca de completado;
  al guardar se escriben **dos ficheros** si hay fotos que borrar: primero
  `SCSHDAT.BIN` y después
  `CMNDAT.BIN`, cada uno con su copia suelta verificada en
  `sdmc:/switch/PokoEdit/backups/`. Antes de escribir se comprueba que los dos
  ficheros siguen siendo los que se abrieron y se crea el journal
  `photo-pair-journal-<hash>.txt` (uno por carpeta de save; el antiguo
  `photo-pair-journal.txt` sin hash también bloquea todas las carpetas hasta
  borrarlo a mano); si `CMNDAT.BIN`
  falla después de escribir
  `SCSHDAT.BIN`, se mira qué hay en disco: si CMNDAT sigue siendo el original,
  SCSHDAT vuelve a su copia verificada (la SD queda como antes); si ya es el
  nuevo fichero verificado, se adopta como guardado; si quedó en un estado
  desconocido, no se toca nada más y se pide restaurar el par desde las copias.
  El journal solo se borra cuando el par está confirmado; si sobrevive, la app
  bloquea la carpeta al abrirla hasta restaurar **ambos** ficheros desde un ZIP
  coherente que contenga `G00/CMNDAT.BIN` y `G00/SCSHDAT.BIN` con datos, y
  borrarlo desde el PC (no vale restaurar solo `SCSHDAT`, solo `CMNDAT` ni un ZIP
  sin el par; mientras exista, Backups rechaza los `CMNDAT` sueltos y los ZIP sin
  ambos, y `X` no crea ZIP). No escribas el save con el juego ni con FTP/MTP
  abiertos: la comprobación final no puede impedir una escritura externa
  concurrente. Si el rollback no puede recargar SCSHDAT en memoria, la pareja en
  disco es coherente pero el journal se conserva hasta que la revises. Los
  `SCSHDAT-*.BIN` **no se listan en la pestaña Backups** (solo los `CMNDAT-*` y
  los ZIP): se restauran desde el PC o con un ZIP completo. Marcos y filtros se
  muestran en solo lectura.
- **Backups**: `-` comprime G00/B00/S00 en un ZIP verificado dentro de
  `sdmc:/switch/PokoEdit/backups/` sin necesidad de guardar; `+` guarda y deja
  además un backup suelto de `CMNDAT.BIN` antes de reemplazar.
- **Restaurar desde la app** (pestaña **Backups**, desde 0.6.0 sin journal):
  un `CMNDAT-*.BIN` se restaura **en sitio** (copia previa del `CMNDAT.BIN`
  actual, `.tmp` validado, promoción y comparación); un ZIP completo se
  **extrae a una carpeta temporal** junto al save y se cambia por **dos
  renombrados de carpeta**: el save actual pasa a `<save>-old-<fecha>` y la
  temporal pasa a ser el save. **No se borra nada**: la carpeta `-old` es la
  vuelta atrás y se borra a mano cuando Pokopia carga. Desde 0.7.0 el
  resultado es explícito: **verificado** (verde), **sustituido sin verificar**
  (rojo, conserva `-old`) o **error**.
- **Modo recuperación**: si el `CMNDAT.BIN` está corrupto o falta (también sin
  `.old`), la carpeta se abre igualmente solo con la pestaña **Backups**, sin
  poder editar ni guardar.
- **Deja elegir la carpeta del save** desde la propia app: navegador de carpetas
  sobre `sdmc:/`, atajos con `Y` (último save, `/nx2-relink/pokopia/save`,
  `/nx2-relink`, `/JKSV`, `/switch`) y arranque en la última carpeta usada.
- **Interfaz 0.3.0**: auto-repeat al mantener, saltos de página, búsqueda y
  filtro en el inventario, buscador del selector sin acentos y por `#ID`,
  indicador de cambios sin guardar, **confirmación con la lista de cambios**
  antes de escribir, progreso en las operaciones largas, pestaña Backups con
  detalle, ajustes en `settings.ini` y **pantalla táctil** (sin probar en
  consola). Detalle en [Controles](#controles-070).
- **0.4.0 (revisión 5)**: un journal pendiente bloquea editar, guardar y el
  backup completo de ese save (también si la limpieza de una restauración
  fallida no pudo borrarlo); un journal `verified` se vuelve a comprobar
  entero antes de borrar nada; la confirmación de restaurar enseña la carpeta
  de destino y el estado del `CMNDAT.BIN` actual y queda ligada a su
  inventario (tamaños y CRC); un `CMNDAT.BIN` actual de versión desconocida o
  corrupto exige `X`; el guardado normal aborta ante un `fsync` con error real.
  Detalle en [revisión 5](docs/REVIEW-5-ASTRA-2026-12-06.md#correcciones-040).
- **0.5.0 (revisión 6, recuperación/journal)**: journal de formato 2 con
  integridad (recuento + CRC del plan, campos y operaciones únicos, fases
  con CRC y en orden, líneas desconocidas rechazadas) ligado a la carpeta y a
  la transacción mostradas; completar y deshacer comprueban **cada copia y el
  árbol entero** antes del primer cambio; deshacer anota su intención antes
  de tocar nada y se puede reanudar; ninguna `.old` se borra sin confirmar
  antes que el backup automático la guarda; restaurar un backup idéntico no
  escribe nada; el guardado normal archiva un `.old` ajeno y avisa de la
  limpieza pendiente; el segundo toque de un doble toque no confirma un
  diálogo recién abierto. Detalle en
  [revisión 6](docs/REVIEW-6-ASTRA-2026-12-06.md#correcciones-050).
- **0.6.0 (diseño simple)**: fuera el journal, el «Completar/Deshacer» y la
  restauración multifichero en sitio (la
  [revisión 7](docs/REVIEW-7-ASTRA-2026-12-06.md) encontró tres bloqueantes
  en ese diseño). Ahora solo hay dos caminos: `CMNDAT` suelto en sitio y ZIP
  por renombrado de carpetas (ver
  [Cómo restaura](#backups-restauración-y-logs)). Un journal que haya dejado
  0.4/0.5 **no se resuelve**: bloquea esa carpeta (sin editar, guardar,
  restaurar ni backup completo) con un aviso que pide terminarlo con la
  versión anterior o desde el PC.
- **0.7.0 (correcciones finales, sin journal)**: estado de la restauración
  `ok`/`warning`/`error`: si la comprobación final tras los renombrados falla
  o difiere, el modal sale **en rojo** («carpeta sustituida, integridad SIN
  confirmar»), enseña la ruta de `-old` y pide **no borrarla**, aunque el
  `CMNDAT` abra; solo una restauración verificada, completa y recargada
  sugiere borrar `-old` tras comprobar Pokopia. Journal 0.4/0.5 estricto:
  cabecera conocida y **una sola** línea `save:` completa (acabada en salto
  de línea, sin `\r`); truncado, repetido o ilegible bloquea **todas** las
  carpetas. Un dedo apoyado antes de abrir una confirmación (o durante una
  operación bloqueante) **no confirma** al soltarlo: hace falta un toque
  nuevo. El ZIP guarda en la confirmación el inventario del destino (ficheros
  con tamaño+CRC, carpetas, temporales y extras) y aborta si cambia antes del
  intercambio (también durante la extracción). El rollback del `CMNDAT`
  verifica la devolución del original; si el principal queda ausente o sin
  verificar, **modo recuperación** y rutas verificadas en el mensaje. Un
  `CMNDAT.BIN` de 0 bytes se repara con un backup suelto tras `X` (copia
  previa vacía verificada byte a byte; espacio = actual + entrante + margen).
  El ZIP parcial explica que la carpeta solo tendrá lo extraído y que hay que
  comprobar las zonas antes de borrar `-old`. Una carpeta vacía de más en el
  save ya no cuenta como «idéntico».
- **No toca la NAND**: todo el trabajo es sobre ficheros de la SD, igual que el
  save que escribe el port de nx2-relink (`/nx2-relink/pokopia/save`).

## Estado

| Fase | Contenido | Estado |
|---|---|---|
| 0 | Formato del save (layout 2.0.1 y 3.0.0), parser y round-trip en PC | ✅ verificado con el save real |
| 1 | NRO: navegador de carpetas + lectura + monedas + inventario | ✅ compila (`PokoEdit.nro`); pendiente probar en consola |
| 2 | Selector de objeto con buscador + flag de colección (0x43) | ✅ implementado |
| 3 | Pintura de objetos, catálogo y flags (táctil desde 0.3.0) | ✅ 0.8.0; pendiente probar en consola |
| 4 | 0.2.0: restaurar desde la app, ZIP en streaming, manifiesto, separador 120/10 | ✅ host tests; pendiente probar en consola |
| 5 | 0.2.1: inventario en el manifiesto, plan de restauración, journal, errores de fsync, modo recuperación | ✅ host tests; pendiente probar en consola |
| 6 | 0.3.0: UI/UX (navegación, búsqueda, diff antes de guardar, Backups con detalle, táctil, ajustes) | ✅ host tests + build; pendiente probar en consola |
| 7 | 0.4.0: correcciones de la revisión 5 (journal, consentimiento `X`, `fsync` en el guardado, diff = escritura, ZIP) | ✅ host tests + UI tests + build |
| 8 | 0.5.0: correcciones de la revisión 6 (recuperación/journal, doble toque, `.old` ajeno, identidad de carpeta, restauración idéntica) | sustituida por 0.6.0 |
| 9 | 0.6.0: restauración simple (CMNDAT en sitio, ZIP por renombrado de carpetas), sin journal; journal 0.4/0.5 bloquea la carpeta | ✅ host tests + UI tests + build; pendiente probar en consola (renombrado de carpetas en `sdmc:` sin probar) |
| 10 | 0.7.0: estado ok/warning/error, journal legado estricto, toque previo anulado, destino ligado a la confirmación, rollback `CMNDAT` verificado, `CMNDAT` de 0 bytes | ✅ host tests + UI tests + build; pendiente probar en consola |
| 11 | 0.8.0: Habitantes, Habilidades, Catálogo, Fotos y Flags, pintura de objetos, cantidades 1..99 con `R3` y confirmación con cada cambio de esas estructuras | ✅ host tests + build; pendiente probar en consola |
| 12 | 0.9.0: save **3.0.0** (`0x02000258`), 6.000 objetos, 255 reacciones, offsets nuevos y Fotos 3.0.0 (dos bancos de 187 + 135 registros de Photo Ops de 234 B) | ✅ round-trip en PC con `testsave-v3`, Docker `gcc:13` + build; pendiente probar en consola |
| 13 | Revisión 3.0.0 (Codex Astra + Opus 5.5): fotos `0x4727A7`, límites de objeto/reacción y suite de tests | ✅ [review](docs/REVIEW-V3-2026-12-12.md); pendiente probar en consola |
| R | Revisiones de Codex Astra 6.2 y Opus 5.5 | ✅ [1.ª](docs/REVIEW-ASTRA-2026-12-06.md) · [2.ª](docs/REVIEW-2-ASTRA-2026-12-06.md) · [3.ª](docs/REVIEW-3-ASTRA-2026-12-06.md) · [Opus](docs/REVIEW-OPUS-2026-12-06.md) · [4.ª](docs/REVIEW-4-ASTRA-2026-12-06.md) · [5.ª](docs/REVIEW-5-ASTRA-2026-12-06.md) · [6.ª](docs/REVIEW-6-ASTRA-2026-12-06.md) · [7.ª](docs/REVIEW-7-ASTRA-2026-12-06.md) |

## Cómo probarlo en la consola

Las pruebas nuevas se hacen siempre sobre una **copia desechable** del save
(otra carpeta, p. ej. `sdmc:/nx2-relink/pokopia/save-prueba`), nunca sobre la
partida real, y con una copia en el PC.

1. **Copia la carpeta del save al PC** (`D:\nx2-relink\pokopia\save`) y crea
   en la SD la copia desechable.
2. Copia `PokoEdit.nro` a `sdmc:/switch/PokoEdit/PokoEdit.nro` (USB Tool, FTP o MTP).
3. Cierra el juego (que no esté corriendo) y abre hbmenu: en esta cadena,
   Zelda → R + A dos veces.
4. En PokoEdit, navega hasta la copia desechable y pulsa **X**.
5. Edita monedas/inventario y pulsa **+**: deja un backup en
   `sdmc:/switch/PokoEdit/backups/` y verifica el fichero antes de reemplazarlo.
6. Comprueba en Pokopia (con la copia puesta como save). Si algo va mal,
   vuelve a PokoEdit con el juego cerrado y restaura desde la pestaña
   **Backups**, o restaura a mano desde el PC como se explica en
   [Restaurar a mano](#backups-restauración-y-logs): descomprimir en una
   **carpeta nueva** y sustituir la del save, **nunca** encima de la existente.

> El NRO no usa `libkaihen`: enlaza el runtime de **libounce** (libnx), SDL2 y
> ficheros, así que debería arrancar en la cadena v5 igual que KaiDump o
> Checkpoint. La única incógnita es el render de SDL2 en Switch 2 con este
> runtime (probado por KaiDump).


## Estructura

```
pokopia-save-editor/
  docs/SAVE-FORMAT.md        offsets y formato, verificado con D:\nx2-relink\pokopia\save
  tools/pokopia_save.py      parser/CLI de referencia (Python)
  tools/build_item_names.py  genera romfs/items/{es,en}.txt desde el archivo del juego
  tools/build_game_data.py   genera romfs/data/{es,en} y las tablas binarias
  tools/check_i18n.py        comprueba las traducciones contra los tr()/trf()
  tools/verify_zip.py        valida un backup ZIP con Python zipfile
  reference/PokoHex/         clon del editor de Windows (GPLv3), fuente del formato
                             (no incluido; necesarios para `make gamedata`)
  reference/PKForge-Switch2/ clon del port de PKForge (referencia de UI; no incluido)
  src/                       NRO en C++ (libnx/libounce + SDL2)
    save.cpp                 lectura/escritura de CMNDAT.BIN
    zip.cpp                  ZIP clásico en streaming (crear, verificar, extraer)
    backup.cpp               backups completos, listado, plan y restauración (sin journal)
    manifest.cpp             lector del manifiesto, compartido por backend y lista
    fsio.cpp                 write/fsync/close/rename/remove con errores propagados
                             (y fallos inyectables en los tests)
    ui_state.cpp             lógica pura de la UI: cursor, auto-repeat, búsqueda,
                             diff, wrap UTF-8, teclas de diálogos, táctil, ajustes
    features.cpp             habitantes, habilidades, flags, catálogo, pintura y fotos
                             sobre el payload 2.0.1 o 3.0.0 (offsets por versión)
    game_data.cpp            tablas de romfs/data (nombres por idioma y bits del catálogo)
    i18n.cpp                 traducciones de la UI (romfs/lang/en/*.tsv) y números
    photo.cpp                G00/SCSHDAT.BIN: cabecera, zlib y Photo Ops
    feature_diff.cpp         líneas de confirmación de las pestañas nuevas
    main.cpp                 dibujo (SDL2) y entrada; no decide nada de save/restore
    tab_villagers.inc        pestañas de PokoHex (se incluyen desde main.cpp)
    tab_abilities.inc
    tab_catalogue.inc
    tab_photos.inc
    tab_flags.inc
    tab_paint.inc            editor de pintura de una ranura del inventario
  romfs/data/                tablas del juego (es/ y en/ + binarias); no incluidas
  romfs/items/               nombres de objeto por idioma; no incluidos
  romfs/lang/en/             traducciones de la UI (*.tsv: core, main, tabs, backend, ui)
  tests/host_test.cpp        tests de host contra el código real
  tests/ui_test.cpp          tests de host de ui_state.cpp
  tests/i18n_test.cpp        tests de host de i18n.cpp
  tests/features_test.cpp    tests de features.cpp
  tests/game_data_test.cpp   tests de game_data.cpp
  tests/photo_test.cpp       tests de photo.cpp
  tests/feature_diff_test.cpp tests de feature_diff.cpp
  tests/third_party/zlib/    zlib vendorizado (licencia zlib) para los tests
```

## Compilar

```powershell
. .\env-nx2.ps1          # desde la raíz del workspace
cd pokopia-save-editor
make -j8                 # deja PokoEdit.nro
```

Con `DEVKITPRO` apuntando a `toolchain\devkitPro` (libounce/libnx + SDL2). El NRO
no usa `libkaihen`: solo SDL2, ficheros y `libnx`, así que debería funcionar en
la cadena v5 (kaiHEN 20261128.1) igual que KaiDump/Checkpoint.

El build funciona sin `romfs/data` y sin `romfs/items`: el NRO arranca, pero el
inventario muestra `#ID` y las pestañas de catálogo/habitantes/habilidades
quedan desactivadas. Los tests que necesitan esas tablas se saltan solos.

Los tests de host se ejecutan en Docker con `gcc:13` (en este PC no hay `g++`
nativo); zlib está vendorizado en `tests/third_party/zlib`:

```powershell
docker run --rm -v "C:\Users\Ander\Documents\Swich\pokopia-save-editor-public:/work" -w /work gcc:13 bash -lc "bash tests/run-all-tests.sh"
```

## Datos del juego (no incluidos)

`romfs/data/` (catálogo, pintura, nombres de habitantes/hábitats/habilidades) y
`romfs/items/` (nombres de objeto) son datos derivados de Pokémon Pokopia y no
se publican. Para generarlos con un dump propio:

- **Nombres de objeto:** `python tools/build_item_names.py --romfs-bin <ruta>/romfs.bin`
  (necesita `LI_C0_R.IDX` y `LD_C0_R.BIN` del dump 3.0.0; también acepta
  `--game-dir <carpeta>`). Deja `romfs/items/{es,en}.txt` con 6.000 ids.
- **Tablas del juego:** clona PokoHex (GPLv3) en `reference/PokoHex` y ejecuta
  `make gamedata`. Escribe `romfs/data/{es,en}` y los binarios de catálogo y
  pintura.

El clon de `reference/` y los saves de prueba (`test-save/`, `testsave-v3/`) no
se publican; los tests que dependen de ellos se saltan si faltan.

## Idiomas

La UI está escrita en español y ese texto es también la clave de traducción:
`tr("Guardar")` devuelve `"Guardar"` en español y el texto inglés cuando el
idioma es inglés y la clave está en `romfs/lang/en/*.tsv`. `trf` traduce una
plantilla con huecos y los rellena después (el inglés puede reordenarlos):

```cpp
set_status(tr("Sin cambios"));
set_status(trf("Ranura {0}: {1} ×{2}", {ui::slot_label(slot), name, count}));
// en English tsv: "Slot {1}: x{2} {0}" vale igual; {{ y }} son llaves literales
```

Para añadir una cadena: envolverla en el código, añadir
`español<TAB>inglés` al `.tsv` que le toque (`core`, `main`, `tabs`, `backend`,
`ui`) y ejecutar `python -I tools/check_i18n.py`: falla si falta una clave, si
sobra una entrada (`--strict`) o si los huecos `{0}`/`{1}` no coinciden. Los
miles los pone `i18n_number()` (`15.700` / `15,700`). El idioma se guarda en
`settings.ini` (`idioma=es|en`) y se cambia en Ajustes; **por defecto es inglés**
(también con un `settings.ini` nuevo o sin la clave). Si `romfs/lang` falta o
está roto, la app cae a español (UI, nombres y ajuste) y no ofrece el inglés.

Las tablas estáticas marcan sus textos con `TR_NOOP("…")` y los traducen con
`tr()` al pintarlos, nunca al inicializarse. **No se traduce** lo que va a disco
o se vuelve a leer: logs, el manifiesto `PokoEdit-backup.txt` del ZIP (se
genera siempre en español con `I18nLangScope`; la pestaña Backups traduce sus
motivos al mostrarlos), el journal de restauración, las claves de
`settings.ini` y las rutas.

## Controles (0.8.0)

Todas las pantallas tienen la **barra de pistas** abajo (cada pista es también
un botón táctil) y una **línea de estado** encima con el último mensaje (verde
hecho, ámbar aviso, rojo error). Los errores graves salen en un modal que hay
que cerrar con `A`. El stick izquierdo mueve igual que la cruceta.

| Pantalla | Controles |
|---|---|
| Navegador | `↑↓` mover (mantener repite; en los extremos salta al otro lado solo con una pulsación), `L/R` página, `A` entra o **abre directamente** una carpeta marcada como save, `X` abre la carpeta actual, `B` sube (dejando el cursor en la carpeta de la que vienes), `Y` atajos, `−` ajustes, `+` salir |
| Monedas | `←→` ±100, `↑↓` ±1.000, `L/R` ±10.000, `X/Y` ±1.000, `A` valor exacto. Muestra el valor al abrir si ha cambiado |
| Inventario | `↑↓` mover, `L/R` página, `←→` cantidad ±1 en 1..99 (tras ~1,2 s mantenido, ±10; una cantidad guardada mayor se conserva y se puede bajar), `R3` 99, `A` en ranura vacía abre el selector y en ranura con objeto un menú (cambiar objeto, cantidad exacta, 99, **Pintura…**, vaciar, **deshacer cambios de la ranura**), `Y` vaciar, `X` buscar/filtrar (nombre, ID o ranura como `B3`; solo ocupadas/vacías), `B` quita el filtro y, sin filtro, vuelve. Las ranuras cambiadas llevan un punto ámbar |
| Selector de objeto | `↑↓` mover, `L/R` página, `ZL/ZR` principio/fin, `X` buscar (sin acentos: `pocion` encuentra «Poción»; varias palabras = todas; un número busca IDs que empiezan así y nombres; `#123` = ID exacto), `Y` con/sin nombre, `B` borra la búsqueda y, si está vacía, cancela. Empieza en el objeto actual de la ranura y marca “en tu colección”. Un ID sin nombre pide un segundo `A` con un aviso **dentro del panel**; mover la selección lo anula |
| Jugador | `A` cambiar nombre |
| Habitantes | `↑↓` mover, `L/R` página, `←→` amistad ±1 (mantener acelera), `A` opciones (amistad exacta, amistad máxima 170, marcar/desmarcar la conversación del nombre, deshacer los cambios del habitante), `X` buscar (nombre o ID), `Y` zona, `B` quitar filtro |
| Habilidades | `←→` (o tocar la subpestaña, o `Y`) cambia de vista (Movimientos, Reacciones, Ruedas), `↑↓` mover, `L/R` página, `A` acciones (aprender el movimiento, desbloquear mejora de comida, Buceo o absorción de líquidos; aprender la reacción; cambiar un hueco del anillo), `X` en Reacciones aprende todas, `B` vuelve a Movimientos |
| Catálogo | `←→` (o tocar la subpestaña, o `Y`) cambia de sección (Pokédex, Hábitats, Fabricación, Cocina), `↑↓` mover, `L/R` página, `A` completa la entrada (y en Pokédex/Hábitats permite marcarla vista/descubierta), `X` abre completar toda la sección o buscar, `B` quita la búsqueda |
| Fotos (2.0.1 / 3.0.0) | `A` carga `SCSHDAT.BIN` si hace falta o abre las opciones del reto (reiniciar, deshacer todos los reinicios), `←→` (o tocar la subpestaña, o `Y`) cambia entre retos y marcos/filtros, `↑↓` mover, `L/R` página. Reiniciar exige confirmación; escribe `SCSHDAT.BIN` y/o `CMNDAT.BIN` según lo que cambie (fotos y marca de completado), con journal si hay que tocar `SCSHDAT.BIN` |
| Flags | `↑↓` mover, `L/R` página, `A` cambia el flag (la primera vez solo avisa), `X` buscar (número o nombre), `Y` alterna solo conocidos/todos, `B` quita la búsqueda |
| Backups | `↑↓` mover, `L/R` página, `A` revisar y restaurar (CMNDAT en sitio; ZIP por renombrado de carpetas), `X` backup completo, `Y` refrescar. Ver abajo |
| Global (editor) | `ZL/ZR` pestaña (o tocar la pestaña; orden: Monedas, Inventario, Jugador, Habitantes, Habilidades, Catálogo, Fotos, Flags, Backups), `+` guardar, `−` backup ZIP, `B` volver |

- **Cambios sin guardar**: la cabecera dice “• N cambio(s) sin guardar” y las
  pestañas con cambios llevan “•”. `B` con cambios pregunta: `A` seguir
  editando, `+` guardar, `B` salir sin guardar.
- **Confirmación al guardar** (activada por defecto): `+` enseña la lista de
  lo que se va a escribir, p. ej. `Monedas: 15.700 → 99.999`,
  `Ranura 37: — → Oro ×7`, `Nombre: sin cambios`, objetos que se marcan como
  obtenidos y ranuras cuyos datos internos (pintura) cambian aunque el objeto
  sea el mismo. También sale una línea por cada cambio de Habitantes,
  Habilidades, Catálogo, Fotos y Flags. Si una ranura cambia de objeto, los dos
  lados llevan el ID (`Algas #7 ×3 → Algas #1212 ×3`): varios IDs comparten
  nombre. `A` guarda,
  `B` vuelve. Se puede desactivar en Ajustes. El indicador de cambios, `B`, la
  confirmación y el guardado usan **la misma comparación de bytes**: si lo
  editado vuelve a ser lo del save, son 0 cambios y `+` no escribe ni hace
  backup («Sin cambios que guardar»). En 1.0.4 no hay flags de colección y no
  se anuncia ninguno.
- **Progreso**: guardar, crear backup, revisar y restaurar muestran un panel
  con el paso actual (fichero que se comprime o fase de la restauración); al
  terminar siempre se vuelve a la pantalla con el resultado.
- **Cambio de pantalla con un botón mantenido**: al cambiar de pantalla,
  pestaña u overlay (también con un toque), los botones que siguen pulsados
  no actúan hasta soltarlos: un `R` mantenido en Backups no suma 10.000
  monedas al pasar a Monedas.
- **Táctil**: tocar una fila la selecciona; tocarla otra vez o doble toque
  equivale a `A` (en Backups solo el doble toque, y aun así abre la
  confirmación). El doble toque solo cuenta si los dos toques caen en **la
  misma fila de la misma lista y pantalla**: dos toques rápidos en filas
  vecinas solo seleccionan la segunda. Deslizar desplaza listas y textos;
  tocar una pestaña o una pista del pie la activa; en los menús, un toque
  elige. **Desde 0.5.0** el segundo toque de un doble toque nunca pulsa un
  botón de una pantalla que abrió el primero: dos toques rápidos en
  «A · restaurar» abren la confirmación pero no la aceptan; hace falta un
  toque nuevo e independiente (vale para cualquier pista que abra un
  diálogo). **Desde 0.7.0**, al cambiar de pantalla (abrir una confirmación
  o un aviso) o volver de una operación bloqueante (teclado, progreso), un
  dedo que ya estaba apoyado queda anulado: al soltarlo no pulsa nada y solo
  cuenta un toque que empiece con la pantalla libre. Se activa con la llamada directa `ActivateTouchScreen` (como
  nx2-flow) **una sola vez y sin abortar**: si falla queda en el log y la
  opción sale “no disponible”; con `touch=0` ni se intenta. La inicialización
  táctil interna de SDL pasa por la misma función (`--wrap`), así que un fallo
  ya no cierra la app. **No probado en consola.**
- **Ajustes** (`−` en el navegador): confirmar antes de guardar, pantalla
  táctil y olvidar la última carpeta. Se guardan en
  `sdmc:/switch/PokoEdit/settings.ini` (`last_dir`, `confirm_save`, `touch`;
  sin datos personales; rutas fuera de `sdmc:/`, con `..` o caracteres de
  control se ignoran; un error de lectura deja los valores por defecto). La
  carpeta se normaliza una sola vez al abrirla (`//`, `/./`, `x/..`, `/`
  final) y esa grafía es la que se abre, se archiva, se restaura y se compara
  con un journal de 0.4/0.5.
  Si no se puede reemplazar el fichero, el anterior se aparta a
  `settings.ini.bak` y se recupera; los ajustes válidos nunca se borran.
- **Teclado**: si el teclado del sistema no abre o falla, el error sale en la
  línea de estado y en el log.
- **Glifos**: si la fuente del sistema no tiene `→ ← ↑ ↓ × • … — « » −`, se
  sustituyen por ASCII (`->`, `x`, `*`, `...`) en vez de salir cuadros. Un
  texto recortado nunca queda en un `…` suelto.

## Backups, restauración y logs

- **`-` en el editor** (o `X` en la pestaña Backups): crea
  `sdmc:/switch/PokoEdit/backups/save-YYYYMMDD-HHMMSS.zip` con **G00, B00 y S00
  completos** (también las carpetas vacías, como `S00/`) más un manifiesto
  `PokoEdit-backup.txt`. Solo se archivan esas tres carpetas: un manifiesto
  viejo que haya quedado en la carpeta del save no estorba. Se escribe como
  `.part`, se sincroniza (`fsync`), se verifica CRC y tamaños entrada por
  entrada, se compara con un **inventario final** del save (ruta, tamaño y
  CRC: si apareció o cambió un fichero mientras se comprimía, no se publica)
  y solo entonces se publica con su nombre final (nunca queda un ZIP de 0
  bytes con nombre válido; si aparece uno, la lista lo marca **incompleto**
  y no se puede restaurar).
- **Manifiesto (formato 2)**: fecha, ruta de origen, versión del save y de
  PokoEdit, `complete: yes|no (motivo)` y el **inventario**: una línea
  `file: <tamaño> <crc32> <ruta>` por fichero y `dir: <carpeta>/` por carpeta.
  Un backup es **completo** si tiene un `G00/CMNDAT.BIN` válido y
  `S00/SYDAT.BIN`; si no, queda marcado como parcial. Cada campo de control
  (`format`, `complete`…) solo puede salir una vez: un manifiesto con dos
  `complete` se rechaza, en la lista y al restaurar (los dos usan el mismo
  lector).
- **`+` al guardar**: tras la confirmación con la lista de cambios, antes de
  reemplazar `CMNDAT.BIN` deja además un backup suelto `CMNDAT-...BIN` en la
  misma carpeta (escrito como `.part`, releído y solo entonces publicado).
  Si ya había un `CMNDAT.BIN.old` de otra operación, no se borra a ciegas:
  si es igual al fichero actual se retira; si no, primero se archiva como
  `CMNDAT-...-old.BIN` verificado. Si al final no se puede borrar el `.old`,
  se guarda igualmente pero sale un aviso de **limpieza pendiente** (nunca un
  «OK» silencioso). Muestra “Guardando y verificando…” mientras trabaja.
- **Pestaña Backups**: último backup ZIP (fecha y tamaño), número de backups,
  total ocupado y espacio libre de la SD (en ámbar si no alcanza para
  restaurar el backup seleccionado). Cada fila dice **tipo** (`ZIP`/`CMNDAT`),
  fecha, tamaño y **estado** (`completo`, `parcial`, `sin inventario`,
  `solo CMNDAT`, `roto`, `ZIP ilegible` o `manifiesto ilegible`), leído del
  manifiesto sin verificar el ZIP entero (la verificación completa se hace al
  pulsar `A`). `sin inventario` es un ZIP legible sin manifiesto; `ZIP
  ilegible`, uno cuyo directorio no se puede leer. El panel derecho muestra el
  detalle del seleccionado: tipo, fecha, tamaño, estado y motivo si es
  parcial, versión del save, nº de ficheros y carpetas, versión de PokoEdit
  que lo creó y la carpeta de backups (para copiarla al PC: no hay gestor de
  ficheros en la app). **No borra backups automáticamente**: los viejos se
  borran desde el PC. En modo recuperación, un aviso en rojo explica que solo
  funciona esta pestaña; si la carpeta está bloqueada por un journal de
  0.4/0.5, el aviso lo dice y `A`/`X` no hacen nada.
  - `A` revisa el backup seleccionado y abre la confirmación; `A` restaura,
    `B` cancela. Si el backup es de **otra versión del save** (p. ej. 1.0.4
    sobre 2.0.1) o el `CMNDAT.BIN` actual **no se puede identificar**
    (versión desconocida, corrupto o ilegible), `A` no vale: hay que pulsar
    `X` a propósito.
  - `X` backup completo ahora, `Y` refrescar, `ZL/ZR` pestañas, `B` volver.
- **Confirmación**: tipo de backup, carpeta del save, estado del
  `CMNDAT.BIN` actual, versión del backup y de la partida y qué va a pasar:
  - `CMNDAT`: «solo se reemplaza G00/CMNDAT.BIN; antes se guarda una copia
    del actual».
  - ZIP: «1. se extrae a `<save>.restored-<fecha>`; 2. el save actual se
    renombra a `<save>-old-<fecha>`; 3. la temporal pasa a ser el save. No se
    borra nada». También avisa si en la carpeta hay algo fuera de
    G00/B00/S00 (se va con el save viejo a `-old`).
  - Notas, espacio necesario frente al libre (rojo si no llega) y, si el save
    ya coincide con el backup, «no se escribirá nada».
- **Cómo restaura** (con el juego y el FTP/MTP cerrados). Sin journal: cada
  camino deja siempre el save original en su sitio o en una ruta que se
  enseña.
  1. **Plan sin tocar nada**: verifica el ZIP (estructura, CRC, rutas
     seguras, sin duplicados, sin descriptores de datos ni solapes) o el
     `CMNDAT-*.BIN`; exige un `G00/CMNDAT.BIN` válido y alguna entrada en
     `S00`; si hay manifiesto de formato 2, el inventario debe coincidir
     **exactamente** con el ZIP. Al ejecutar se repite el plan: si el backup o
     el save cambiaron desde la confirmación, no se toca nada. Si el save ya
     es idéntico al backup (mismo `CMNDAT`, o mismos ficheros de
     G00/B00/S00 con tamaño y CRC), no se hace nada.
  2. **`CMNDAT-*.BIN` (en sitio)**: lee y valida el backup una vez (esos bytes
     son los que se escriben aunque el fichero cambie después), guarda una
     **copia verificada del `CMNDAT.BIN` actual** en la carpeta de backups,
     escribe `CMNDAT.BIN.tmp` y lo relee, aparta el actual como
     `CMNDAT.BIN.old` (comprobando que es el que se confirmó: si el juego lo
     cambió, lo devuelve y aborta), promueve el `.tmp` y lo compara. Si algo
     falla se devuelve el original y **se relee** para confirmarlo; si ni eso
     se puede (o el promovido no se puede retirar), el editor pasa a **modo
     recuperación** y el error dice si `G00/CMNDAT.BIN` falta o no está
     verificado, y solo nombra el `.old` o la copia previa si se han releído
     (el editor recupera el `.old` al abrir si falta el principal). Un `.old`
     pendiente impide restaurar un `CMNDAT`. Un `CMNDAT.BIN` actual de 0
     bytes (corrupto) se reemplaza tras `X`; su copia previa vacía se
     verifica byte a byte.
  3. **ZIP (dos renombrados)**:
     1. Extrae las entradas de G00/B00/S00 a `<save>.restored-<fecha>`
        (carpeta hermana, mismo volumen) y comprueba ficheros, tamaños, CRC,
        carpetas, `G00/CMNDAT.BIN` válido y `S00`.
     2. Renombra el save a `<save>-old-<fecha>` (nombre único). Si falla, no se
        ha tocado nada y la temporal se conserva (puedes borrarla).
     3. Renombra la temporal a `<save>`. Si falla, devuelve `-old` a `<save>`
        y conserva la temporal; si tampoco puede, el error enseña **las dos
        rutas** (el original en `-old` y la copia restaurada en la temporal)
        para renombrar una desde el PC.
     4. **No borra nada**: ni la carpeta `-old` (es el rollback) ni una
        temporal que quede tras un fallo. Cuando Pokopia cargue la partida,
        borra `-old` a mano.
     - Antes del paso 2 vuelve a leer el destino (ficheros con tamaño y CRC,
       carpetas, `.tmp`/`.old` y nombres fuera de G00/B00/S00) y lo compara
       con lo que enseñó la confirmación: si el juego escribió una zona
       mientras tanto, aborta sin renombrar y conserva la temporal.
     - Tras el paso 3 relee el save entero (ficheros, carpetas, sin
       temporales, `CMNDAT` válido). Si todo cuadra el resultado es **ok**
       (modal verde). Si no, es **warning**: la carpeta ya se sustituyó pero
       la integridad **no está confirmada**; el modal sale en rojo con la
       ruta de `-old` y pide no borrarla, aunque el `CMNDAT` abra.
     - **ZIP parcial** (sin manifiesto completo): la carpeta del save solo
       tendrá lo que trae el ZIP y puede faltar alguna zona; lo anterior queda
       entero en `-old`. Comprueba en Pokopia que están todas tus zonas antes
       de borrarla (la confirmación y el resultado lo dicen).
  4. Recarga el editor comprobando antes la estructura (`CMNDAT.BIN` y
     `S00`); si no carga, pasa a **modo recuperación**. Solo una restauración
     **ok**, de ZIP completo y que recarga, sugiere borrar `-old`.
- **Journal de 0.4/0.5** (`backups/restore-journal.txt`): desde 0.6.0 ya no
  se escriben ni se resuelven. Solo se considera legible con cabecera
  `PokoEdit restore journal 1` o `2` y **exactamente una** línea
  `save: <carpeta>` completa (acabada en salto de línea; se quita un `\r`
  final de CRLF; la carpeta debe ser absoluta). Truncado, con dos líneas
  `save:`, de formato desconocido o ilegible: bloquea **todas** las carpetas.
  Si existe y nombra la carpeta abierta (o no se puede leer qué carpeta
  nombra), esa carpeta se abre **bloqueada** en modo
  recuperación con un aviso permanente: no se edita, no se guarda, no se
  restaura y no se hace backup completo (la app y el backend lo rechazan). El
  journal y el save no se tocan: termina o deshaz esa restauración con la
  versión anterior de PokoEdit, o revisa el save desde el PC y borra el
  journal a mano.
- **Modo recuperación**: también si `CMNDAT.BIN` está corrupto o falta junto a
  su `.old`; el navegador marca esas carpetas como “sin CMNDAT (recuperar)”.
  Un `CMNDAT.BIN` válido sin `S00` también abre en recuperación (“sin S00
  (recuperar)”): el navegador y el editor usan la misma regla.
  Solo funciona la pestaña Backups (restaurar o crear un backup). Una carpeta
  totalmente vacía (sin `G00` ni `S00`) no se reconoce como save: crea dentro
  una carpeta `G00` o `S00` vacía desde el PC para poder restaurar en ella.
- **Restaurar a mano desde el PC**: descomprime G00/B00/S00 en una **carpeta
  nueva**, compruébala (`tools/verify_zip.py`) y sustituye la del save con el
  juego cerrado; no descomprimas encima de una partida existente (los
  ficheros que no estén en el ZIP se quedarían).
- **Log**: `sdmc:/switch/PokoEdit/PokoEdit.log` (rota a `.1` al pasar de
  512 KB) con arranque, carpeta abierta, monedas/objetos (sin el nombre del
  jugador), backups, planes, copias previas, carpetas `-old`/temporales,
  journals de 0.4/0.5 detectados, guardados, restauraciones, errores y salida.
- **Límites**:
  - ZIP clásico, sin ZIP64: archivo < 4 GiB, ≤ 65.535 entradas y **512 MiB
    por entrada** (configurable con `zip_set_max_entry_bytes`). Sin cifrado,
    sin descriptores de datos (bit 3), sin multidisco ni entradas solapadas;
    cada caso tiene su mensaje. El solape se mide con la cabecera local real
    (incluido su campo extra) y los datos de cada entrada no pueden pasar del
    inicio de la siguiente. Todas las entradas juntas no pueden superar
    **2 GiB** descomprimidas. El manifiesto se escribe y se lee con un límite
    de **1 MiB**; el formato debe ser conocido y `complete: yes` exacto, y sus
    líneas `dir:` deben coincidir con las carpetas del ZIP. `.tmp`/`.old` se
    reconocen sin distinguir mayúsculas. Valen los ZIP de PokoEdit y los de
    Python `zipfile` escritos a fichero.
  - La lectura es **en streaming**: solo el EOCD y el directorio central
    (≤ 16 MiB) van a RAM; cada entrada se descomprime o copia y se comprueba su
    CRC con buffers de 64 KiB. El manifiesto (≤ 1 MiB) y el `CMNDAT.BIN`
    (≤ 64 MiB) se leen a memoria solo tras comprobar su tamaño. Al crear, los
    ficheros de más de 1 MiB se guardan sin comprimir (STORE) en streaming; los
    pequeños, con deflate en memoria. Si un fichero cambia de tamaño mientras
    se copia (también los pequeños), el backup falla.
  - Restaurar un ZIP necesita espacio para la copia extraída (lo que ocupa
    descomprimido, ~43 MB con `test-save`): el save viejo se queda en `-old`
    hasta que lo borres. Un `CMNDAT` necesita el tamaño del actual (copia
    previa) más el del backup (`.tmp`) y 1 MiB de margen. El aviso de poco
    espacio de la pestaña Backups es orientativo (backup seleccionado +
    16 MiB); la cifra exacta sale en la confirmación.
  - Los ficheros `.tmp`/`.old` del save no se incluyen en los backups ni se
    extraen; un `CMNDAT.BIN.tmp` huérfano se sobrescribe.
  - Si `fsync` no existe en el sistema de ficheros (`ENOSYS`/`EINVAL`/
    `ENOTSUP`) se considera hecho; cualquier otro error se propaga. Desde
    0.4.0 vale también para `+` (guardar), que usa las mismas funciones.
  - Solo `ENOENT` es «no existe»; cualquier otro error al consultar una
    carpeta del save (p. ej. `EIO` o `ENOTDIR` en `B00`) o el journal de
    0.4/0.5 falla (o bloquea) en vez de tratarse como ausente.

## Tests

- `bash tests/run-all-tests.sh`: todas las suites (host, `game_data`,
  `features`, `photo` y `feature_diff`). En este PC no hay `g++` nativo: se
  ejecutan en Docker con `gcc:13` (comando al final).
- `python tools/roundtrip_test.py` (o `make test`): lee el save real, modifica
  monedas, una cantidad y un objeto nuevo, y valida la escritura sobre una
  copia temporal. Acepta una ruta: `python tools/roundtrip_test.py test-save`.
- `bash tests/run-host-tests.sh`: compila el **código real** (`save.cpp`,
  `zip.cpp`, `backup.cpp`, `manifest.cpp`, `log.cpp`, `fsio.cpp`) contra zlib y ejecuta los tests de host
  (2.0.1, 1.0.4, versión desconocida, nombre inválido, fingerprint,
  recuperación `.old`, aborto con `.old` no removible, crecimiento y
  encogimiento, nombres mixtos, **backups del save real de `test-save`**, **ZIP
  completo con CRC**, incluidos dos backups en el mismo segundo), además de:
  - **ZIP de 200 MiB** (disperso, en `/tmp`, fuera del repo): crear, verificar
    y extraer sin cargar el ZIP en RAM (crecimiento de RSS medido) y detección
    por CRC de un byte cambiado; **límite por entrada**.
  - **Rutas maliciosas** (`../`, absolutas, `C:`, `\`, duplicados).
  - **Restauración 0.6.0** (los tests del journal de 0.2.1–0.5.0 se quitaron
    con él):
    - `CMNDAT` válido (en sitio, copia previa verificada, nada más cambia),
      idéntico (no escribe ni copia), inválido y basura (rechazo sin escribir).
    - `CMNDAT` cambiado: backup cambiado entre plan y ejecución (rechazo),
      backup cambiado **tras validar** (se escriben los bytes validados),
      `CMNDAT` del save cambiado por el juego a mitad (se deja el del juego,
      sin `.tmp`/`.old`), `EIO` al promover (vuelve el original), `EIO` al
      promover y al devolver (queda `.old`, el error lo dice y el editor lo
      recupera) y `.old` pendiente (rechazo).
    - ZIP por renombrado: contenido exacto (también carpetas vacías), save
      anterior entero en `<save>-old-<fecha>`, sin temporal ni ZIP
      automático, sin borrados; ZIP idéntico (no hace nada, sin segundo
      `-old`); segunda restauración con otro nombre `-old` único.
    - Fallos: `EIO` en el renombrado 2 (save intacto, temporal conservada y
      citada); en el 3 (rollback devuelve el original, temporal conservada);
      en el 3 y en el rollback (las dos rutas en el error, nada perdido);
      `ENOSPC` al extraer (save intacto, temporal conservada).
    - ZIP con rutas maliciosas (`../`, absolutas, `\`, `./`), duplicados
      (también por mayúsculas), sin `S00`, sin `CMNDAT`, `CMNDAT` inválido y
      manifiesto que miente: rechazo sin crear carpetas. Otra versión: solo
      con `X`. Save con `CMNDAT` corrupto (solo con `X`) o ausente.
    - **Journal de 0.4/0.5**: bloquea su carpeta (también escrita con `./`),
      no otras; ZIP, `CMNDAT` y backup completo rechazados; save, journal y
      backups intactos; journal ilegible bloquea todo; sin journal vuelve a
      funcionar.
    - Save real (`test-save`): backup → editar → restaurar ZIP → bytes
      idénticos al original y copia editada en `-old`.
  - **0.7.0 (revisión 8)**:
    - Comprobación final tras los renombrados que falla (fichero cambiado,
      `CMNDAT` inválido, carpeta vacía que falta): estado **warning**, aviso
      con la ruta de `-old` y «no lo borres», `-old` intacto; una restauración
      verificada es **ok**.
    - Journal legado con CRLF (bloquea su carpeta, `\r` quitado), `save:`
      truncada, cola truncada, dos `save:`, `save:` vacía, formato 3 y ruta
      relativa (bloquean todo); bien formado de otra carpeta (solo bloquea
      esa). En todos: backup completo y restaurar rechazados, save (con su
      `CMNDAT.BIN.old` pendiente) y journal intactos.
    - Destino cambiado entre confirmación y ejecución (otro `STGDAT`, carpeta
      nueva) y durante la extracción: rechazo sin renombrar, temporal citada.
    - Rollback de `CMNDAT`: retirar el promovido falla pero el original vuelve
      verificado (sin recuperación); retirar y devolver fallan (recuperación,
      `.old` verificado citado); principal ausente (recuperación, copia previa
      citada).
    - `CMNDAT` de 0 bytes: exige `X`, se repara, copia previa vacía
      verificada; espacio = actual + entrante + margen.
    - ZIP parcial: nota de zonas y `-old`, zonas solo en `-old`; carpeta
      vacía de más ya no es «idéntico».
  - Se mantienen: deflate de 65.537/131.073 bytes con el escritor propio y
    con **ZIP de Python** (`tests/make_py_zips.py`), descriptor de datos
    rechazado; fichero que crece durante el backup; manifiesto suelto en el
    save; ZIP de 0 bytes; enlaces simbólicos; `EIO` en el `fsync` de
    `save.cpp`; Ash → Gary → Ash sin escritura; ZIP con entrada escondida en
    el campo extra, datos que pisan la siguiente entrada, presupuesto total y
    manifiesto de **exactamente 1 MiB aceptado** y de 1 MiB + 1 rechazado (al
    escribir y al leer); `.old` ajeno en el guardado normal; manifiesto con
    dos `complete`; normalización de carpetas.

  - **UI (`tests/ui_test.cpp`, 0.3.0)**: ciclo de pestañas (también con
    monedas no editables y en modo recuperación), cursor y scroll con listas
    vacías, cortas y de 130, salto en los extremos solo con pulsación,
    auto-repeat simulado (retardo, ritmo, ritmo rápido, botones que no repiten,
    botón tragado tras cerrar el teclado y paso por 2³² ms), búsqueda sin
    acentos, por varias palabras, `#ID` y orden de resultados, filtro de
    ranuras, textos del diff, números (vacío, `NaN`, negativos, separadores,
    desbordamiento), wrap y recorte UTF-8 (rutas largas cortadas tras `/`),
    prioridad de overlays y teclas de cada diálogo (A+B cancela, versión
    distinta solo con `X`), menús con opciones
    deshabilitadas, gestos táctiles (toque, doble toque, arrastre) y
    `settings.ini` (validación y escritura con `.tmp`). **0.4.0**: botón
    mantenido al cambiar de pestaña (no repite hasta soltarlo), doble toque en
    filas vecinas, listas y pantallas distintas, diff con nombres repetidos
    (`#ID`) y conciliación con la comparación de bytes, `fit_text` sin `…`
    suelto ni desbordes, y `settings.ini` con el `rename` fallido (los ajustes
    válidos se conservan; carga desde `.bak`). **0.5.0**: doble toque sobre
    «A · restaurar» (el segundo toque no confirma; uno nuevo sí), diff
    «— → Algas #7 ×3» con nombres ambiguos, `settings.ini` con error de
    lectura y manifiesto con campos repetidos. **0.7.0**: informe de
    restauración (ok verde con sugerencia de borrar `-old`; warning rojo sin
    sugerencia aunque recargue; ok con recarga fallida en rojo; ZIP parcial
    con aviso de zonas; error y no-op) y dedo apoyado antes de abrir la
    confirmación o durante una operación bloqueante (no confirma al soltar;
    el siguiente toque nuevo sí; el doble toque se sigue detectando).

  En Windows, con `gcc:13` (no hay `g++` nativo):
  `docker run --rm -v "C:\Users\Ander\Documents\Swich\pokopia-save-editor:/work" -w /work gcc:13 bash -lc "bash tests/run-all-tests.sh"`.
- **PokoHex 0.8.0**:
  - `tests/features_test.cpp`: habitantes (amistad, techo de 170, amistad por
    encima del techo conservada, conversación del nombre), habilidades
    (aprendizaje, anillos, Buceo, absorción, mejoras de comida), flags,
    catálogo (bits y desbloqueos), pintura de objetos y Photo Ops.
  - `tests/game_data_test.cpp`: tablas de `romfs/data` (es/en), visibilidad y
    nombres del catálogo, tablas de cocina, item paint y recarga de idioma.
  - `tests/i18n_test.cpp`: claves y fallback, `trf` con huecos reordenados y
    llaves, escapes del TSV, duplicados, líneas mal formadas y `i18n_number`.
  - `tests/photo_test.cpp`: SCSHDAT (cabecera, zlib, entradas, reinicio,
    backup suelto y escritura verificada).
  - `tests/feature_diff_test.cpp`: líneas de confirmación de las pestañas
    nuevas.
- `python tools/verify_zip.py <backup.zip> test-save`: validación independiente
  del ZIP con `zipfile` (CRC, contenido, carpetas, ficheros esperados de
  G00/B00/S00 y, en formato 2, el inventario del manifiesto entrada a
  entrada); muestra el manifiesto y no lo cuenta como fichero del save.

## Créditos y licencia

- Formato y tablas de nombres: **PokoHex** de berichan (GPLv3), a su vez basado
  en el estilo de NHSE.
- Interfaz: inspirada en **PKForge** de sofianeelhor / sh00kapic (GPLv3).
- Este proyecto se distribuye bajo **GPLv3** por derivarse de ambos.
- Pokémon y Pokopia son marcas de Nintendo / Creatures / GAME FREAK / The
  Pokémon Company. Sin afiliación.
