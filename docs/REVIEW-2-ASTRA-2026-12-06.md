# Revisión 2 de Codex Astra 6.2 (2026-12-06)

Segunda pasada, sobre el estado con nombre del jugador y tests de host.
Modelo: `codex/gpt-6.2-astra`, reasoning `high`. Solo lectura.

## Veredicto original

> “Corregiría la promoción y la restauración antes de probar el guardado en
> consola, incluso con una copia desechable.”

El fallo: si fallaba `CMNDAT.BIN → .old`, el código seguía e intentaba
`.tmp → CMNDAT.BIN`; podía terminar sin copia recuperable y anunciar una
restauración que no había ocurrido. **Corregido en la misma sesión.**

## Hallazgos y estado

| # | Sev. | Hallazgo | Estado |
|---|---|---|---|
| 1 | Bloqueante | Seguía tras fallar el primer `rename`; restauración sin comprobar | ✅ aborta si no puede apartar el original; comprueba cada restauración y conserva `.old` si falla |
| 2 | Alta | Cambio entre la huella y la promoción acababa en `.old` borrado | ✅ el fichero apartado se compara con `current` antes de promover; si difiere, se restaura y se cancela |
| 2b | Alta | Backup con `stat` + `fopen("wb")` no exclusivo entre editores | ✅ `O_EXCL` con reintento de sufijo y fallback si el FS no lo soporta |
| 3 | Media | Recuperación solo si falta el principal; verificación solo del payload | ✅ se prueba el `.old` si el principal es ilegible; el fichero promovido se compara byte a byte con `output` |
| 4 | Media | Pico de memoria con varias copias de hasta 64 MiB | ✅ se liberan buffers y se elimina el `SaveFile` de verificación; comparación por fichero completo |
| 5 | Media | UTF-8 aceptaba sobrelargos, sustitutos y C1 | ✅ decodificador estricto (sobrelargos, surrogates, >U+10FFFF, C0/C1) |
| 6 | Media | `Abajo+Y` vaciaba la ranura siguiente; `Abajo+A` confirmaba el siguiente objeto | ✅ una acción por fotograma: movimiento, acción o picker, nunca dos |
| 7 | Baja | 1.0.4 sin aviso al abrir; ayuda incompleta; búsqueda no se podía vaciar | ✅ aviso al abrir, ayudas con ZL/ZR/B y `ask_text` permite vaciar la búsqueda |
| 8 | Baja | Catálogo sin dependencias de las tablas; fallo silencioso si falta | ✅ prerrequisitos ES/EN y aviso; el selector cae a IDs si no hay catálogo |

## Tests

Se añadieron al host test:

- backup manual sobre el **save real de `test-save`** (2.0.1, 22.600 monedas)
  creando la carpeta de backups desde cero,
- dos backups en el mismo segundo con nombres distintos,
- nombres mixtos: solo se renombran las copias que coinciden,
- byte exacto `0x43` y vecinos intactos en la tabla de colección,
- UTF-8 inválido: sobrelargos, sustitutos, >U+10FFFF y controles C1,
- aborto con `.old` no removible (el destino queda intacto).

Resultado: **all host tests passed**, incluido el save real. El round-trip de
Python también pasa con `test-save` (61.932 B físicos).

## Pendiente

1. Probar el NRO en consola con una copia desechable (SDL2, `swkbd` y render).
2. Inyectar fallos de espacio/lectura durante la promoción (los tests cubren
   abortos lógicos, no un FS lleno real).
3. Pintura y táctil.
