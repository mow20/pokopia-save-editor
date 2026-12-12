# Revisión 3 de Codex Astra 6.2 (2026-12-06)

Tercera pasada, centrada en el backup ZIP completo y los logs. Modelo:
`codex/gpt-6.2-astra`, reasoning `high`. Solo lectura.

## Veredicto original

> “Sí, se puede probar Minus en consola sobre una copia desechable, con Pokopia
> cerrado y el original conservado en el PC. Todavía no usaría el ZIP como
> única copia de recuperación.”

## Hallazgos y estado

| # | Sev. | Hallazgo | Estado |
|---|---|---|---|
| 1 | Alta | Un fallo de `lstat`/`readdir` se saltaba ficheros y aun así podía anunciar “backup completo” | ✅ aborta ante error de enumeración o metadatos |
| 2 | Alta | Colisión de nombre y carrera `stat`/`fopen`: podía pisar un backup | ✅ reserva el nombre final con `O_EXCL`, parte en `.part`, publica solo tras verificar |
| 3 | Alta | Suma de offsets en 32 bits y `inflate` reservando tamaños declarados sin límite | ✅ comprobaciones por resta, tope de 64 MB por entrada y `bad_alloc` controlado |
| 4 | Alta si el juego escribe | Mezcla de generaciones entre enumeración y lectura | ⚠️ mitigado con aviso “Cierra el juego”; la detección por huellas queda pendiente |
| 5 | Media | Pico de memoria y límites aplicados tarde | ✅ bajar a 128 MB ZIP / 64 MB entrada, comprobar cada `ftell` y recuentos |
| 6 | Media | El verificador no comparaba cabecera local/central ni EOCD exacto | ✅ compara flags, método, CRC y tamaños; exige sección central exacta y recuentos |
| 7 | Media | El ZIP se escribía directamente con extensión final | ✅ `.part` + verificación + publicación; si falla se conserva el parcial |
| 8 | Media | Sin comprobar solapamiento origen/destino | ✅ rechaza backups dentro del save o al revés |
| 9 | Media | Si el primer `rename` funciona y falla la comprobación, el mensaje decía “no se toca” | ✅ separa ambos resultados, intenta restaurar y muestra la ruta |
| 10 | Baja | Minus dentro del diálogo de descarte y ruta antigua en verde | ✅ Minus se ignora en el diálogo; la línea dice “Último backup OK” |
| 11 | Baja | Rotación del log solo al reabrir; datos personales en el log | ✅ nombre del jugador ya no se escribe; queda rotación por tamaño al abrir |
| 12 | Baja | Directorios vacíos y exclusiones `.tmp/.old` | ⚠️ se mantiene la exclusión de temporales propios; no se guardan directorios vacíos |

## Verificación

- Host tests con `test-save` (2.0.1, 22.600 monedas): backup completo, segundo
  backup en el mismo segundo, rechazo de solapamiento, ZIP corrupto y truncado,
  lectura de `G00/B00/S00`, log y rotación.
- ZIP real validado con Python `zipfile`: **42.668.700 B, 14 entradas, `testzip`
  OK** y contenido idéntico a `test-save`.
- Todos los tests C++ pasan en Docker (g++ 13 + zlib).

## Pendiente

1. Probar el NRO en consola con una copia desechable y Pokopia cerrado.
2. Copiar el ZIP de vuelta al PC y validarlo antes de usar `+`.
3. Detección de cambios durante la copia (huellas al terminar) y pintura/táctil.
