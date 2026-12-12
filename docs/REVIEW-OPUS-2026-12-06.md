# Revisión de Claude Opus 5.5 (2026-12-06)

Revisión independiente de solo lectura. Modelo `claudeAgent/claude-opus-5-5`,
effort `high`.

## Veredicto original

> “Sí, ya se puede probar en consola con una copia desechable. No lo usaría con
> la partida real hasta corregir B1, A1 y A2.”

Matiz importante: el port de nx2-relink y PokoEdit se lanzan desde hbmenu, así
que no pueden correr a la vez; el único escritor concurrente realista es
FTP/MTP desde el PC.

## Hallazgos y estado

| # | Sev. | Hallazgo | Estado |
|---|---|---|---|
| B1 | Bloqueante | Abrir podía borrar un `CMNDAT.BIN` legible si había un `.old`, aunque el fallo fuera de versión no soportada o lectura transitoria | ✅ solo se recupera si el principal **no existe**; el `.old` se valida entero (cabecera + zlib) antes de promover; si existe principal, no se toca nada |
| A1 | Alta | `remove(.old)` sin comprobar y aviso solo de `.tmp` | ✅ el `.old` rancio se comprueba al guardar; el aviso de `.old` se muestra al abrir y la recuperación se registra |
| A2 | Alta | Errores críticos en un toast de 4 s, con rutas cortadas | ✅ modal persistente con ajuste de línea; A lo cierra |
| A3 | Alta | Carpetas solo con `.old` marcadas como save normal | ✅ etiqueta ámbar “recuperable (.old)” y modal tras recuperar |
| M1 | Media | Límite de 128 MB y verificación cargando el ZIP en RAM | ✅ (0.2.0) lectura en streaming: solo EOCD + directorio central en RAM, entradas con buffers de 64 KiB; ZIP clásico < 4 GiB y 512 MiB por entrada; test de 200 MiB con +160 KiB de RSS |
| M2 | Media | `errno` tras `readdir` no probado en libnx | ⏳ pendiente de autotest en consola |
| M3 | Media | Inventario plano 130; PokoHex separa 120 + 10 | ✅ (0.2.0) separador cyan y ranuras `B1`–`B10` |
| M4 | Media | IDs sin nombre seleccionables con Y | ✅ doble pulsación de A para confirmar |
| M5 | Media | Izquierda con cantidad 1 vaciaba la ranura | ✅ se queda en 1; vaciar solo con Y |
| M6 | Media | `valid_save_folder` por fila y fotograma | ✅ cacheado en `refresh_browser` |
| M7 | Media | README desalineado (v5, libounce, `-`, ±10.000) | ✅ corregido |
| M8 | Media | `memcmp` del nombre local antes del límite | ✅ límites primero |
| Baja | — | `.part`, mayúsculas en `inside()`, buffer swkbd, nombre solo espacios, recorte de monedas, texto tras guardar, A en el diálogo, contraste, versión duplicada | ✅ la mayoría corregidos |

## Lo que confirmó

- La escritura coincide con `PokoHex.Write()` y los offsets son correctos.
- La promoción `.tmp`/`.old` compara bytes y restaura correctamente, salvo B1.
- El ZIP real de `test-save` (42.668.700 B, 14 entradas) es válido e idéntico.
- Los tests de host son efectivos, pero faltan inyección de fallos de FS,
  autotest en consola y un save con las 12 zonas.

## Pendiente antes de la partida real

1. Probar en consola: arrancar, navegar, abrir, `-` y validar el ZIP en el PC,
   editar +1 moneda, guardar y comprobar que Pokopia carga (host MKW).
2. Autotest en consola de `O_EXCL`, `rename`, `fsync`, `readdir/errno` y
   `localtime`.
3. ~~Streaming del ZIP (M1) y separador 120/10 (M3).~~ Hechos en 0.2.0, junto
   con la restauración desde la app (pestaña Backups).
