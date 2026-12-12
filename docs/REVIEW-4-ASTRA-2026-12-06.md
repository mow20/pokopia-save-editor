# Revisión 4 de Codex Astra 6.2 (max) y correcciones de 0.2.1 (2026-12-06)

Revisión de PokoEdit 0.2.0 (NRO 19.764.925 B, `49D71A5C…E634855`) centrada en
la restauración desde la app. Correcciones implementadas por Claude Opus 5.5 en
**0.2.1**. Sin consola: validado con tests de host, Python y build del NRO.

## Hallazgos y estado

| # | Sev. | Hallazgo | Corrección en 0.2.1 |
|---|---|---|---|
| 1 | Bloqueante | Un ZIP con solo `G00/CMNDAT.BIN` y `S00/` vacío escribía 1 fichero y retiraba 13; el siguiente ZIP perdía `S00` vacío | Manifiesto **formato 2** con inventario (`file: <tamaño> <crc32> <ruta>`, `dir:`) y `complete: yes/no (motivo)`. Solo un backup **completo** (inventario idéntico al ZIP, `CMNDAT` válido y `S00/SYDAT.BIN`) retira ficheros. ZIP parcial, antiguo, sin manifiesto o externo: **solo escribe lo que trae y no borra nada**. La confirmación lista las rutas que se retiran y las que se conservan. El escritor guarda también las carpetas (vacías incluidas) |
| 2 | Bloqueante | Restauración interrumpida: varios `.old` y la app rechazaba restaurar | **Journal** `backups/restore-journal.txt` escrito y sincronizado antes del primer cambio (save, origen, backup automático, carpetas a crear, acción y tamaño/CRC de destino y original por fichero) con fases `staged` y `verified`. Al abrir esa carpeta: modo recuperación y diálogo **completar / deshacer / más tarde**. La ruta del backup automático va al log **antes** de restaurar |
| 3 | Bloqueante | Un fallo de `fsync`/EIO se daba por bueno y se borraban los `.old` | Capa `fsio` (write, flush+fsync, close, rename, remove) que propaga el error en `zip_create`, `zip_extract_*`, la copia preparada y el journal. Ningún original ni `.old` se borra con un error pendiente. El backup automático se publica (verificado, nombre final) antes de promover |
| 4 | Alta | Un fichero creado tras el backup automático se perdía; 3→7 B pasaba como backup válido | Antes de promover se relee el save con CRC y se compara con el inventario del backup automático: si hay altas, cambios o bajas, aborta sin tocar nada. Los `.old` se comprueban contra ese inventario antes de borrarlos. Los ficheros pequeños comprueban también el tamaño listado (y que no crecen) |
| 5 | Alta | `CMNDAT` suelto validado antes de copiar; sin control de versión | Se copia a `.tmp`, se valida ese `.tmp` cerrado, se promueve y el fichero final se compara con su tamaño/CRC. Si el origen cambia tras confirmar, aborta. Versión distinta (p. ej. 1.0.4 sobre 2.0.1): la API la rechaza sin `allow_version_change` y la UI exige `X` en vez de `A` |
| 6 | Alta | DEFLATE válido de Python (65.537/131.073 B) declarado truncado; el escritor fallaba con 65.537 ceros | La última llamada a `inflate` puede ir con `avail_in == 0`; truncado solo si no hay progreso. Se mantienen CRC, longitud y sobrantes |
| 7 | Alta | Pestaña Backups inaccesible con `CMNDAT` corrupto o ausente (también sin `.old`) | **Modo recuperación**: la carpeta se abre solo con Backups, sin editar ni guardar. Tras una recarga fallida después de restaurar se bloquea la edición y se muestra el error y la ruta del backup automático |
| M | Media | Tipos/enlaces, memoria/espacio, flags ZIP, conflicto del manifiesto, ZIP de 0 B | Enlaces o entradas especiales en el save: error (nunca se escribe a través de un enlace); destinos `.tmp`/`.old` deben ser ficheros normales; carpetas creadas, en el journal y se quitan al deshacer. Tamaño comprobado antes de reservar (manifiesto ≤ 1 MiB, `CMNDAT` ≤ 64 MiB). Espacio: plan con bytes necesarios, comprobado con `statvfs` antes de empezar; el aviso de la lista usa el backup seleccionado. Errores específicos para descriptor de datos, cifrado, multidisco, ZIP64 y solapes. Solo se archivan G00/B00/S00. Se escribe solo el `.part`: no hay reserva de 0 B; un ZIP de 0 B se lista como **incompleto** y no se restaura |

## Tests nuevos (host)

`bash tests/run-host-tests.sh` (contenedor `espressif/idf:release-v6.1`):

- ZIP parcial (solo `CMNDAT` + `S00/`): 1 escrito, 0 retirados, 13 intactos;
  el siguiente backup lleva `S00/` y es completo; manifiesto que miente,
  rechazado; save con `S00` vacío → backup parcial que no retira.
- Interrupción simulada en **cada paso** del hook (18 pasos): para cada uno,
  completar y deshacer; 36 caídas resueltas, árbol final idéntico al backup o
  al estado previo, sin `.tmp`/`.old`, carpeta creada retirada al deshacer, y
  un journal pendiente bloquea otra restauración.
- Fichero creado tras el backup automático o tras preparar: restauración
  rechazada, nada perdido.
- Fallos inyectados: `fsync` EIO al preparar, en el backup automático y en el
  journal; escritura ENOSPC; cierre EIO; `rename` EIO puntual (rollback
  limpio) y persistente / ENOSPC (journal + `.old` conservados, luego
  deshacer); `remove` EIO en la limpieza (journal, luego completar).
- `CMNDAT.tmp` cambiado tras validar (rechazo y rollback), origen cambiado
  tras confirmar, 1.0.4 sobre 2.0.1 (rechazo sin confirmación, OK con ella).
- Deflate 65.537/131.073 B (escritor propio y ZIP de Python), descriptor de
  datos rechazado con mensaje propio, datos dañados detectados.
- Fichero que pasa de 3 a 7 B durante el backup, manifiesto suelto en el save,
  ZIP de 0 B, enlace simbólico, restaurar sobre `CMNDAT` corrupto o ausente.
- Se mantienen todos los tests anteriores (ZIP de 200 MiB: +320 KiB de RSS).

Se comprobó que los tests muerden: con el inflate antiguo, sin la relectura
previa a promover o con `fsync` silenciado fallan 17 comprobaciones.

## Pendiente / límites conocidos

- **Sin probar en consola.** En especial: `fsync` en libnx (si devuelve
  `ENOSYS`/`EINVAL`/`ENOTSUP` se considera hecho), `rename` sobre FAT (el código
  siempre comprueba que el destino no existe), `statvfs` y `readdir/errno`.
- No se hace `fsync` de directorios (no disponible en FAT/libnx): tras un corte
  justo después de un `rename`, el journal sigue permitiendo completar o
  deshacer, pero no se ha probado con cortes reales de corriente.
- La UI del modo recuperación y del diálogo del journal solo se ha compilado;
  la lógica que usa está cubierta por los tests de host.
- Un `.old` suelto sin journal (p. ej. de un guardado de 0.2.0 interrumpido)
  sigue bloqueando la restauración: se resuelve abriendo el save (si falta el
  principal) o desde el PC.
- “Completo” exige `G00/CMNDAT.BIN` válido y `S00/SYDAT.BIN`; `B00` no se exige
  porque no sabemos si existe en todas las partidas.
- Los ZIP de 0.2.0 (manifiesto sin inventario) se tratan como parciales: se
  restauran sin retirar nada.
