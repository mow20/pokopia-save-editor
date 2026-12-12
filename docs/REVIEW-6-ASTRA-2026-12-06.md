# Revisión Astra 6.2 max — PokoEdit 0.4.0 (2026-12-06)

Revisión final de solo lectura sobre 0.4.0. NRO 19.994.301 B,
SHA-256 `A2C6D78729334C74462D42CCCC2CE34BA6DD3AF683E7F2FFBC652D204FAD9CC8`,
NACP 0.4.0. Host/UI tests, Python, ZIP 200 MiB y DEFLATE 65.537/131.073 OK.

## Veredicto

> UI y edición de 0.4.0: sí, en consola con copia desechable.
> Restauración en la partida real: **no**.

## Bloqueantes (recuperación/journal)

| # | Hallazgo | Fix |
|---|---|---|
| 1 | Rollback con `.old` dañado: `verify_completed_state` detecta la discrepancia, pero `rollback` devuelve el `.old` dañado como principal, borra journal y dice “se deshicieron los cambios” | Verificar todas las copias a devolver antes del rollback; ante discrepancia conservar candidatos y journal; comparar el árbol final con el inventario original antes de declarar limpio |
| 2 | “Completar” promueve un `.tmp` dañado antes de comprobarlo; después “Deshacer” falla; también completa con árbol distinto del ZIP | Verificar todos los `.tmp`, originales, `.old` y destinos ya promovidos antes del primer rename de recuperación; revalidar inventario completo considerando operaciones aplicadas; discrepancia = dejar el árbol como estaba |
| 3 | “Completar” borra las últimas copias originales si desaparece el ZIP automático (solo lo consulta si falta un `.old`) | Antes de limpiar, verificar que el ZIP automático sigue legible y contiene cada original a descartar (tamaño+CRC) |
| 4 | `EIO` al persistir `verified` + `EIO` en rollback deja la partida a medias y `can_complete=false`/`can_revert=false`; línea de fase truncada; fallo al borrar journal | Fallo de sincronización = resultado incierto; persistir intención de rollback antes de deshacer y hacerla reanudable; registros de fase íntegros/generaciones verificables; no anexar a línea truncada |
| 5 | Operación corrupta del journal ignorada: “Completar” devuelve éxito, deja `.old` huérfano y borra journal | Recuento/integridad del plan, campos y operaciones únicas, transiciones válidas, rechazar líneas desconocidas; vincular resolución a carpeta+transacción mostrada |

## Altas

- **Doble toque en “A · restaurar”**: el primer toque abre el diálogo y el segundo confirma la restauración completa. Invalidar el gesto al cambiar pantalla y exigir un toque nuevo e independiente.
- **Guardado normal**: puede borrar un `.old` válido ajeno; `EIO` al retirar el `.old` final devuelve éxito. Bloquear/archivar y verificar `.old` de procedencia desconocida; publicar el backup suelto desde `.part` tras releerlo; reportar limpieza pendiente.
- **Identidad de carpeta**: `./` en `settings.ini` permite publicar ZIP completo con journal `staged`; `restore_journal_resolve` no recibe la identidad confirmada. Normalizar antes de abrir/comparar/escribir/resolver.
- **ZIP manual “completo” con inventario incompleto** (zona añadida tras enumerar); `ENOTDIR` en `B00` tratado como ausente. Comparar contenido archivado con inventario final estable antes de `complete: yes`; solo `ENOENT` = ausente.
- **Restaurar `CMNDAT` suelto habilita edición sin `S00`**: revalidar estructura después de restaurar, completar y deshacer.

## Medias/bajas

- Restaurar ZIP idéntico reescribe 4/4 ficheros y crea otro backup: omitir ficheros con tamaño+CRC iguales; no-op si no hay cambios/retiradas; carpetas vacías.
- Manifiesto con dos `complete` contradictorios obtiene permiso de retirada; lista/backend con parser distinto. Campos de control únicos y parser compartido.
- `journal_left=false` con `EIO` en `lstat` del journal; `rmdir` ignorado. Propagar estado incierto.
- Recuperación de carpetas vacías falla al ejecutar; registrar estado vacío o explicar limitación.
- Diff “vacío → Algas” sin ID en nombres ambiguos; `settings_load` sin `ferror`.
- README contradictorio entre primera prueba y restauración manual.

## Aprobado

- Bloqueantes 4 y 5 de la ronda anterior: `fsync` del guardado normal (12/12 combinaciones `EIO`/`ENOSPC` abortan conservando el principal) y diff efectivo (`Ash→Gary→Ash` = 0).
- Consentimiento `X` para CMNDAT desconocido/corrupto; detección de destino cambiado entre plan y backup.
- UI/edición y ZIP streaming.

## Criterio para partida real

Convertir los cinco fallos y el doble toque en regresiones; interrumpir también el **segundo arranque** dentro de Completar/Deshacer; ciclo en v5 sobre copia: edición, ZIP, restauración, completar y deshacer con cortes controlados, comparación de rutas/SHA-256 y carga en Pokopia.

## Correcciones (0.5.0)

Build: `PokoEdit.nro` **0.5.0** (NACP 0.5.0), 20.055.741 B, SHA-256
`768C897A2FAFBDC860C0838866C9CA9EDA22CEB8CC80A0F5CE9EA76C8395CB6F`.
Host tests y UI tests OK (Docker `espressif/idf:release-v6.1`), `make -j8`
sin avisos, `tools/roundtrip_test.py test-save` OK y `tools/verify_zip.py`
OK (14 ficheros, `complete: yes`) sobre un ZIP nuevo de una copia de
`test-save`. **Sin probar en consola.**

### Bloqueantes

1. **Rollback con `.old` dañado**: el rollback en proceso usa ahora el mismo
   deshacer comprobado que el journal (`revert_journal`). Antes de cualquier
   cambio clasifica cada operación (principal, `.tmp`, `.old` con tamaño y
   CRC) y compara el árbol entero con lo esperado; un `.old` que no es el
   original rechaza el deshacer sin tocar nada, conserva journal y copias y
   no anota `rollback`. Tras deshacer, el árbol se compara con el inventario
   del backup automático (guardado en el journal) antes de borrar el journal.
2. **Completar con `.tmp` dañado / árbol distinto**: completar clasifica cada
   operación y compara el save entero con el estado esperado según las
   operaciones ya aplicadas **antes del primer `rename`**; cualquier
   discrepancia (un `.tmp` dañado, una zona añadida) no toca nada. En la
   restauración normal, cada `.tmp` se vuelve a comprobar justo antes de
   promover, y tras promover se verifica el árbol entero.
3. **ZIP automático desaparecido**: completar exige, antes de mover nada, que
   el backup automático liste cada original (tamaño + CRC) y lo verifica
   entero otra vez antes de borrar la primera `.old` (también en la
   restauración normal). Si no, no se borra ninguna `.old` ni el journal.
4. **Resultados inciertos**: un fallo al anotar una fase (incluido `fsync`)
   es incierto; las fases se anotan como registros con CRC, se releen, y una
   última línea cortada se ignora y se recorta (`ftruncate`) antes de anexar.
   Deshacer anota `rollback` **antes** del primer cambio (si no puede, no
   toca nada) y se puede reanudar; desde `rollback` solo se puede deshacer.
   «Deshacer» se ofrece siempre (con las `.old` o extrayendo los originales
   del backup automático), así que nunca quedan las dos opciones
   deshabilitadas. Un fallo al borrar el journal (o un `lstat` que no da
   `ENOENT`) deja `journal_left = true` y el editor bloqueado.
5. **Integridad del plan**: journal formato 2 con identificador de
   transacción, inventario previo, recuento y CRC del plan (`plan:`), campos
   de control únicos, operaciones/carpetas/inventario únicos, operaciones
   coherentes con el inventario, fases con CRC y en orden, y rechazo de
   cualquier línea desconocida. `restore_journal_resolve` recibe la carpeta
   y la transacción del diálogo y rechaza cualquier otra. Un journal de
   0.4.0 (formato 1) no se lee.

### Altas

- **Doble toque**: `ui::button_tap_acts` — el segundo toque de un doble
  toque no pulsa un botón de una pantalla distinta de la del primero; vale
  para todas las pistas (también las que abren confirmaciones).
- **Guardado normal**: un `CMNDAT.BIN.old` previo se retira solo si es igual
  al fichero actual; si no, se archiva antes como `CMNDAT-...-old.BIN`
  verificado (un `.old` que no es fichero normal o no se lee aborta). El
  backup suelto se escribe como `.part`, se relee y se publica. Un fallo al
  borrar el `.old` final devuelve éxito con `SaveFile::warning()` y la app lo
  muestra (modal + estado ámbar).
- **Identidad de carpeta**: `normalize_save_folder` (`//`, `/./`, `x/..`,
  `/` final) se aplica una vez al abrir y en el backend (backup, plan,
  ejecución, journal, resolución); el journal exige la grafía normalizada.
- **ZIP manual con inventario incompleto**: tras verificar el `.part`, un
  inventario final del save (ruta, tamaño, CRC y `.old` presentes) debe
  coincidir con lo archivado; si no, no se publica. Solo `ENOENT` es
  ausente (también en `zip_create`, `scan_save`, `exists`, el journal y la
  clasificación del `CMNDAT` actual).
- **`CMNDAT` suelto sin `S00`**: `try_load_save` comprueba la estructura
  (`save_folder_complete`) antes de cargar, así que tras restaurar,
  completar o deshacer una carpeta sin `S00` sigue en recuperación; el plan
  lo avisa.

### Medias y bajas

- Restaurar un ZIP idéntico: los ficheros con tamaño y CRC iguales no se
  reescriben; sin nada que escribir, retirar ni crear, la restauración es un
  no-op (sin backup automático ni journal). Una carpeta vacía que falta se
  crea (y deshacer la quita).
- Recuperación de carpetas vacías: el backup automático de un save vacío
  (solo carpetas) se registra (`allow_empty`) en vez de fallar; restaurar en
  una carpeta totalmente vacía funciona en el backend. Limitación: la app no
  reconoce una carpeta sin `G00` ni `S00` como save (documentado en el
  README).
- Manifiesto: lector compartido `manifest.cpp` (lista y backend) con campos
  de control únicos: dos `complete` se rechazan.
- `rmdir` comprobado (`io_rmdir` + `lstat`) en deshacer y en la limpieza de
  la preparación.
- Diff: `compute_diff` acepta un predicado de nombres ambiguos y la app lo
  rellena desde el catálogo («— → Algas #7 ×3»).
- `settings_load` comprueba `ferror` y no aplica una lectura a medias.
- README: la primera prueba y la restauración manual quedan unificadas
  (copia desechable; descomprimir siempre en una carpeta nueva).
- No hecho en esta ronda: `swkbd`, `fit_text` y rendimiento (sin cambios).

### Tests añadidos

Host: `.old` dañado durante la promoción; `.tmp` dañado en `staged` y zona
añadida tras `staged`; ZIP automático borrado (en `staged` y `verified`);
`EIO` al anotar `verified` + `EIO` en el rollback (1 y 2 `fsync` fallidos,
resolviendo con completar y con deshacer), fase cortada, fase dañada, `EIO`
al borrar el journal al resolver; journal con operación borrada, repetida o
renombrada, línea desconocida, campo repetido, formato 1, otra transacción y
otra carpeta; `.old` ajeno en el guardado normal y `EIO` al borrar el `.old`
final; carpeta con `./`/`x/..`; ZIP manual con zona añadida y `ENOTDIR` en
`B00`; `CMNDAT` suelto sin `S00`; restauración idéntica, con un fichero
distinto y solo de carpeta vacía (más su deshacer); restaurar en carpeta
vacía; manifiesto con dos `complete`; `journal_left` con `EIO` en `lstat`;
`rmdir` fallido; interrupciones en el **segundo arranque** (30 escenarios,
177 caídas dentro de Completar/Deshacer, cada una seguida de un tercer
arranque que termina con el árbol del backup o el previo). UI: doble toque
sobre «A · restaurar», diff con nombres ambiguos, `settings.ini` con error de
lectura, manifiesto con campos repetidos.

Ajustes de tests existentes por cambio intencionado: la restauración del ZIP
de `test-save` escribe 3 ficheros (los distintos) en vez de todos; el journal
`verified` ofrece también deshacer; el fixture deja 3 `.old` (SYDAT es
idéntico y no se reescribe); la prueba de interrupción del primer arranque
cubre 16 pasos (32 caídas).

### Pendiente

- Ciclo en consola sobre una copia desechable (ver
  [CONSOLE-TEST](CONSOLE-TEST-2026-12-06.md#pendiente-050)).
- Nueva revisión antes de usar la restauración en la partida real.
