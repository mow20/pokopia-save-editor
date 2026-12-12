# Revisión Astra 6.2 max — PokoEdit 0.5.0 (2026-12-06)

Revisión final de solo lectura. NRO 20.055.741 B,
SHA-256 `768C897A2FAFBDC860C0838866C9CA9EDA22CEB8CC80A0F5CE9EA76C8395CB6F`,
NACP 0.5.0.

## Veredicto

> UI y edición en v5: sí, con copia desechable y original en el PC.
> **Restauración sobre la partida real: no.**

## Bloqueantes

| # | Hallazgo | Fix |
|---|---|---|
| 1 | Journal con plan truncado tras empezar la promoción: Deshacer acepta el prefijo, borra journal y deja árbol distinto | Publicar plan inicial completo/verificado desde nombre provisional; sin `end` íntegro, conservar journal y bloquear edición |
| 2 | Reintento confía en una fase cuyo `fsync` falló: segunda llamada lee el registro visible, omite sync, borra `.old` y journal, éxito | Barrera de persistencia del journal antes de la primera mutación de Undo y antes de limpiar originales en Complete; si falla, conservar copias |
| 3 | Undo declara recuperado un save y la recarga promueve un `CMNDAT.BIN.old` ajeno (operación Create) | Inventariar temporales y rechazar `.old` inesperado en Create; validar resultado de Undo antes de permitir la carga ordinaria |

## Altas

- Guardado normal puede devolver un `.old` dañado al principal y decir “se restauró el original”; conservar candidatos, bloquear edición y verificar antes de declarar recuperación.
- `stat` con `EIO` se confunde con ausencia; `rename` puede sustituir un `.old` ajeno. Consulta de tres estados (presente/ENOENT/error).
- Completar y Deshacer necesitan comprobaciones distintas del ZIP automático; un ZIP sin `S00` idéntico permitió limpiar los `.old`.
- La verificación del árbol omite directorios vacíos; registrar y comparar carpetas.
- ZIP manual puede marcar `complete: yes` con un `CMNDAT` inválido del mismo tamaño; validar la entrada del `.part`.
- Un contacto táctil iniciado antes del diálogo puede confirmar al soltar; vincular gesto a pantalla y soltar dedos al abrir confirmaciones.
- Identidad de carpeta solo pliega mayúsculas ASCII; acentos pueden dar dos claves en exFAT.

## Medias/bajas

- `journal_left=false` con `EIO` en `lstat` inicial.
- Confirmación y ejecución calculan distinto el espacio libre.
- Backups muestra “completo” para formato desconocido; `settings_load` acepta >16 KiB; README contradice qué `.tmp` descarta Undo.
- 0.5.0 rechaza journals formato 1 de 0.4.0.

## Confirmado

- Los tres cambios de expectativas de tests están justificados.
- 32 cortes iniciales + 177 del segundo arranque; ZIP 200 MiB; DEFLATE 65.537/131.073; manifiesto 1.048.576 aceptado / +1 rechazado.
- Correcciones de REVIEW-6 para `.old` alterado en operación prevista, `.tmp` dañado en Complete, zona añadida, ZIP automático ausente con originales a retirar, fase final cortada, duplicados y operaciones desconocidas.
- No-op idéntico, consentimiento por versión, recarga que exige CMNDAT+S00, auto-repeat entre pestañas, IDs ambiguos.

## Criterio para partida real

Convertir los 3 bloqueantes y el `.old` dañado en regresiones; ciclo en v5 sobre copia con edición, ZIP, restauración, Complete y Undo con estados preparados, comparando rutas, directorios vacíos y SHA-256, y cargando la copia en Pokopia.
