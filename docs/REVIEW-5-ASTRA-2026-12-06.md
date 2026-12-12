# Revisión Astra 6.2 max — PokoEdit 0.3.0 (2026-12-06)

Revisión completa de solo lectura. Modelo `codex/gpt-6.2-astra`,
`reasoningEffort: max`.

## Veredicto

> “Sí probaría la UI de PokoEdit 0.3.0 en consola sobre una copia desechable,
> en una carpeta distinta de la partida. No daría el visto bueno para restaurar
> ni para guardar sobre la partida real con este NRO.”

Verificado: NRO 19.957.437 B, SHA-256 `2ED2CD81…B122623`, NACP 0.3.0, RomFS
4.600 filas; host tests, UI tests, round-trip Python y ZIP de 14 ficheros OK.

## Bloqueantes

| # | Hallazgo | Fix |
|---|---|---|
| 1 | Completar un journal `verified` puede certificar un save incorrecto y borrar `.old`; no se verifica CRC de todos los destinos antes de limpiar | Verificar destinos, retirados y `.old` por tamaño/CRC antes del primer borrado; discrepancia = conservar copias y journal |
| 2 | Una restauración fallida puede dejar el journal y el editor habilitado; `revert_staging()` descarta errores de limpieza | Propagar limpieza incompleta, conservar journal y recompobar antes de guardar |
| 3 | La pestaña Backups puede crear un ZIP “completo” de una restauración a medias | Bloquear `X`/`−` mientras haya journal o marcar explícitamente parcial; aplicarlo también en el backend |
| 4 | El guardado normal de `CMNDAT` ignora `EIO` de `fsync`; devuelve éxito y borra `.old` | Usar `fsio` en `save.cpp`, abortar antes de promover y limitar el fallback a “no soportado” |
| 5 | “Sin cambios” puede escribir y saltarse `confirm_save` con nombres duplicados (`Ash→Gary→Ash` cambia otra copia) | Fijar los campos del nombre activo al cargar y compartir la misma comparación de cambios efectivos; diff 0 = no escribir |

## Altas

- Versión desconocida del save actual se puede sobrescribir con `A`; distinguir ausente/corrupto/EIO/versión desconocida y pedir consentimiento explícito.
- La confirmación no está vinculada al contenido del destino; guardar inventario CRC del destino y contrastarlo antes de promover.
- La protección del journal depende de la grafía de la ruta; normalizar identidad de carpeta y validar `dir:`.
- Inventario incompleto puede conceder retiradas (`lstat` de raíz tratado como ausente, `format >= 2`, `dir:` omitidos).
- El táctil opcional puede impedir el arranque si `hidInitializeTouchScreen` falla; inicialización táctil no fatal.

## Medias

- Auto-repeat cruza de pestaña: mantener `R` en Backups y pasar a Monedas cambió 123 → 10.123. Consumir controles al cambiar pantalla/pestaña/modal.
- Táctil: doble toque en filas contiguas puede abrir la fila equivocada; el aviso de ID sin nombre se dibuja detrás del panel.
- Diff de inventario: flags de colección ficticios en 1.0.4 y 970 nombres repetidos (IDs 7 y 1212 = “algas”); incluir ID cuando cambia la identidad.
- Navegador/editor discrepan en recuperación (CMNDAT válido sin `S00` se abre en edición normal).
- ZIP: solapes con campo extra, límite por siguiente entrada, presupuesto antes de inflar y manifiesto >1 MiB.
- `settings.ini`: un fallo de `rename` puede borrar la configuración válida.

## Bajas

- Rendimiento: vistas de inventario reconstruidas dos veces por fotograma; consultas SD mientras dibuja; hook de progreso reinicia el temporizador.
- `swkbd` falla en silencio; `fit_text` devuelve `…` si el glifo excede; documentación táctil/consola desalineada.

## Criterio de aprobación

- Regresiones de los 5 bloqueantes y cruces pestaña/fila.
- Ciclo en consola sobre copia desechable: guardar, restaurar, completar y deshacer, comparar **todos** los ficheros y cargar en el juego.

## Correcciones (0.4.0)

Aplicadas por Opus 5.5 el 2026-12-06. Validado con host tests, UI tests,
`tools/roundtrip_test.py`, `tools/verify_zip.py` y el build del NRO; **sin
probar en consola**.

Build: `PokoEdit.nro` 0.4.0, 19.994.301 B, SHA-256
`A2C6D78729334C74462D42CCCC2CE34BA6DD3AF683E7F2FFBC652D204FAD9CC8`.

### Bloqueantes

1. **Journal `verified`**: `verify_completed_state` comprueba, antes del primer
   borrado, cada destino (tamaño + CRC), que los retirados no existan y cada
   `.old` contra el original; si un `.old` ya no está y el journal es
   `verified`, el backup automático debe verificarse y guardar esa entrada con
   el mismo tamaño y CRC. Se usa al terminar la transacción y al completar un
   journal. Deshacer pasa antes por `verify_revertable`. Cualquier
   discrepancia: «no se borra nada» / «no se deshace nada», journal conservado
   y sin éxito.
2. **Restauración fallida**: `revert_staging` devuelve si quedó algo y solo
   borra el journal cuando no queda ningún `.tmp`; `abort_staging` marca
   `journal_left` y el error dice que el editor queda bloqueado. Los rechazos
   de `restore_journal_resolve` también marcan `journal_left`. La app relee el
   journal tras cualquier fallo de restaurar o resolver y, si sigue, bloquea
   editar y guardar (`journal_blocks`).
3. **Backup completo con journal**: `backup_full_save_ex` rechaza el backup si
   hay un journal de esa carpeta (o un journal ilegible); la app lo bloquea
   también en `X`/`−`. Los `.old` pendientes marcan el manifiesto como parcial.
4. **`save.cpp`**: usa `io_fwrite`/`io_sync`/`io_close`; un `fsync` con error
   real aborta; solo `ENOSYS`/`EINVAL`/`ENOTSUP`/`EOPNOTSUPP` cuentan como
   hecho (también con errores inyectados).
5. **Nombres duplicados**: al cargar se fijan los campos que tienen el nombre
   activo; volver al nombre original restaura los bytes. `has_changes()`
   (comparación de bytes) gobierna el indicador, `B`, la confirmación y el
   guardado (`reconcile_diff`); diff 0 = sin escritura ni backup.

### Altas

- `CMNDAT.BIN` actual clasificado (`Valid`/`Absent`/`Unreadable`/`Corrupt`/
  `UnknownVersion`); todo lo que no es válido ni ausente exige `X`, con nota de
  que el backup automático no será restaurable desde la app.
- La confirmación guarda el inventario del destino (tamaño + CRC) y lo compara
  con el del backup automático antes de promover; el diálogo enseña la carpeta
  de destino y el estado del `CMNDAT.BIN`.
- `save_folder_key`/`same_save_folder` (mayúsculas, `//`, `/` final); el
  journal valida `dir:` (solo G00/B00/S00, nombres seguros), números y
  `save:` sin `..`.
- `ENOENT`/`ENOTDIR` son ausencia; cualquier otro error de `lstat` (raíz de
  G00/B00/S00, journal, destinos) falla.
- Manifiesto estricto: formato conocido, `complete: yes` exacto, `dir:`
  comparadas con el ZIP, `.tmp`/`.old` sin distinguir mayúsculas.
- Táctil: `ActivateTouchScreen` una sola vez, no fatal, omitida con
  `touch=0`; la llamada de SDL se redirige con
  `-Wl,--wrap=hidInitializeTouchScreen`.

### Medias y bajas

- `InputGate`: cambio de pantalla/pestaña/overlay traga los botones mantenidos.
- Doble toque solo en la misma pantalla, lista y fila (`row_tap_acts`).
- Aviso de ID sin nombre dentro del panel y desarmado al cambiar la selección.
- Diff con `#ID` cuando una ranura cambia de un objeto a otro; sin flags de
  colección en 1.0.4.
- Navegador y editor: un `CMNDAT` válido sin `S00` va a recuperación.
- Backups: «sin inventario» (sin manifiesto) frente a «ZIP ilegible».
- ZIP: cabecera local real (campo extra) en los solapes, límite por la
  siguiente entrada, presupuesto total (2 GiB) y manifiesto ≤ 1 MiB al
  escribir y al leer.
- `settings.ini`: el fichero válido se aparta a `.bak` y se recupera; carga
  desde `.bak` si falta.
- `swkbd`: fallos al crear/mostrar en log y en estado.
- `fit_text` nunca devuelve un `…` suelto ni excede el ancho.
- Rendimiento: vista de inventario cacheada, diff una vez por fotograma,
  estado del navegador calculado al refrescar, progreso limitado a 80 ms
  salvo cambio de paso.

### Tests añadidos

Host: journal `verified` manipulado (5 casos + deshacer), `EIO` en `fsync` del
`.tmp` + `EIO` al borrar journal/`.tmp`, backup completo bloqueado (grafías),
`fsync` en `save.cpp`, Ash → Gary → Ash, 1.0.4 sin colección, `CMNDAT` actual
desconocido/corrupto con y sin `X`, destino cambiado tras el plan, journal
malicioso, `EIO` en `lstat` de `B00`, ZIP (extra, siguiente entrada,
presupuesto, manifiesto > 1 MiB). UI: `InputGate`, toques en filas vecinas,
diff con nombres repetidos y `reconcile_diff`, `fit_text`, `settings.ini` con
`rename` fallido.

### Pendiente

- Ciclo completo en consola sobre una copia desechable (ver
  [CONSOLE-TEST](CONSOLE-TEST-2026-12-06.md#pendiente-040)).
