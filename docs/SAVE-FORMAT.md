# Formato del save de Pokémon Pokopia (Switch 2)

Verificado el **2026-12-06** contra el save real del port de nx2-relink
(`D:\nx2-relink\pokopia\save`, versión 2.0.1, jugador `matumow`); los offsets de
las estructuras de 0.8.0 se han copiado de `src/features.hpp`/`.cpp` y de
`src/photo.cpp` el **2026-12-08**. La versión **3.0.0** se ha añadido el
**2026-12-12** contra `testsave-v3/G00/CMNDAT.BIN` (jugador `matumow`, 110
objetos, 78.550 monedas).
Fuente del formato: [PokoHex](https://github.com/berichan/PokoHex) (`PokoHex.Core/Save`),
contrastado byte a byte con `tools/pokopia_save.py`.

## Carpetas

La consola guarda el save como una carpeta (no un fichero único). El port
`nx2-relink` la escribe tal cual en `sdmc:/nx2-relink/pokopia/save/`:

```
save/
  G00/                 ranura principal (la que carga el juego)
    CMNDAT.BIN         save común: jugador, inventario, monedas, flags, catálogo
    STGDAT01.BIN …     mapas por zona (STGDAT12 incluido), ~3-4 MB comprimidos
    SCSHDAT.BIN        fotos y Photo Ops (ver abajo)
  B00/                 copia de seguridad rotativa (mismos ficheros)
  S00/
    SYDAT.BIN          metadatos del sistema (2.009 B); no hace falta tocarlo
```

PokoHex exige que existan `G00/CMNDAT.BIN` y `S00/`. Nosotros validamos lo mismo.

## `G00/CMNDAT.BIN`

Cabecera de **0x130** bytes y payload **zlib**:

| Offset | Tipo | Valor / significado |
|---:|---|---|
| 0x00 | u32 LE | magia `0x31227687` |
| 0x04 | u32 LE | versión del layout (`0x02000046` = 1.0.4, `0x0200017D` = 2.0.1) |
| 0x08 | u32 LE | tipo `0x40001` |
| 0x10 | i32 LE | longitud activa del fichero (cabecera + zlib) |
| 0x130… | zlib | payload comprimido |

El resto de la cabecera se conserva tal cual al reescribir. Al comprimir de
nuevo, PokoHex mantiene el tamaño original del fichero si el zlib nuevo es más
pequeño y solo actualiza la longitud de 0x10. Nosotros haremos lo mismo.

### Offsets dentro del payload descomprimido

| Campo | 1.0.4 (`0x02000046`) | 2.0.1 (`0x0200017D`) |
|---|---:|---:|
| Tamaño del payload | `0x3EF3DC` | `0x470CED` (4.656.365 B) |
| Nombre del jugador | `0x3ECF92` | `0x46E0E5` |
| Inventario (130 ranuras) | `0x3ED7C1` | `0x46ECEA` |
| Life Coins | — (no editable) | `0x46D080` (i32) |
| Habitantes (1050 × 374 B) | — | `0` |
| Casas de habitantes (21 B cada una) | — | `0x79824` |
| Habilidades del jugador (696 B) | — | `0x405047` |
| Flags de funciones (32 B) | — | `0x220F04` |
| Colección de objetos | — | `0x402ED9` (4.600 bytes, 1 por ID) |
| Pokédex | — | `0x426EFF` |
| Hábitats | — | `0x4256FF` |
| Recetas (fabricación) | — | `0x3FCB4C` |
| Cocina | — | `0x3FEE74` |
| Historial de fotos | — | `0x467E5E` |
| Marcos y filtros de foto | - | `0x467EDE` (`0x467E5E` + 128) |

### Offsets de 3.0.0 (`0x02000258`)

El payload descomprimido mide **`0x47BAA5` (4.700.837 B)**. La actualización
3.0.0 mueve casi todo lo que hay después de los habitantes y cambia dos
tamaños: la tabla de objetos obtenidos pasa de 4.600 a **6.000** ids y las
reacciones de 128 a **255**. Los habitantes (0, 374 B) y sus casas (`0x79824`,
21 B) no cambian.

| Campo | 3.0.0 |
|---|---:|
| Tamaño del payload | `0x47BAA5` |
| Habitantes (1050 × 374 B) | `0` |
| Casas de habitantes (21 B) | `0x79824` |
| Flags de funciones (32 B) | `0x227DEA` |
| Recetas (1500 × 6 B) | `0x406E9E` |
| Cocina (101 B) | `0x4091C6` (`0x406E9E` + 9000) |
| Colección de objetos (6.000 B) | `0x40D22B` |
| Habilidades del jugador | `0x40F911` |
| Hábitats (512 × 12 B) | `0x430048` |
| Pokédex (1.024 B) | `0x431848` |
| Historial de fotos (128 B) | `0x4727A7` |
| Marcos y filtros (80 B) | `0x472827` |
| Life Coins (i32) | `0x477A35` |
| Nombre del jugador (9 × 25 B) | `0x478A9A` |
| Inventario (130 × 5 B) | `0x479AA2` (final − `0x2003`) |

- **Habilidades**: 64 movimientos de 8 B en `0x40F911`; anillo de 8 B en
  `+512`; **255** bytes de reacciones en `+520`; anillo de 24 pares en
  `+775` (`0x40FC18`), no en `+648` como en 2.0.1. El bloque entero mide
  **823 B** (696 en 2.0.1).
- **Objetos**: la tabla de colección tiene **6.000** bytes; los ids 4.600…
  5.999 son nuevos y el juego no los ha rellenado en la partida de prueba. Los
  nombres se extraen del archivo de idioma del propio juego
  (`LI_C0_R.IDX`/`LD_C0_R.BIN`: tabla de objetos de 6.000 registros de 56 B y
  el índice `u16` en `+34`; tablas de 4.000 nombres por idioma) con
  `tools/build_item_names.py`. La app usa 6.000 líneas; los ids que el archivo
  deja vacíos (DLC ausente o ids sin uso) se muestran como `#ID`.
- **Fotos**: el historial de retos sigue midiendo 128 B y el bloque de marcos
  y filtros 80 B; **no renumera los retos**: los IDs de `SCSHDAT.BIN`
  (3, 7, 22, 26, 47, 48, 49, 61 y 64) aparecen exactamente en `0x4727A7`, y
  los estilos quedan en `0x472827`. La pestaña Fotos también funciona en 3.0.0
  con los dos bancos de `SCSHDAT.BIN` (ver abajo).
- La tabla de recetas y la de cocina mantienen 1.500 y 101 entradas.

### `SCSHDAT.BIN` en 3.0.0

La versión del fichero es **`0x04000202`** (antes `0x04000006`) y el payload
descomprimido mide **`0x4EEE37D` (82.764.669 B)**. El reparto es:

| Región | 3.0.0 |
|---|---:|
| Descriptores del banco 0 (187 × u32) | `0` |
| Registros del banco 0 (187 × 234 B) | `0x2EC` |
| Descriptores del banco 1 (135 × u32) | `0xADDA` |
| Registros del banco 1 (135 × 234 B) | `0xAFF6` |
| `u64` longitud del pool 0 | `0x12B5C` = 47.872.000 |
| Pool 0 (187 × 256.000 B) | `0x12B64` |
| `RocketHouse` (2 × u64 + 256.000 B) | `0x2DBA364` |
| `m_bDataInitialized` | `0x2DF8B74` = `0x01` |
| `u64` longitud del pool 1 | `0x2DF8B75` = 34.560.000 |
| Pool 1 (135 × 256.000 B) | `0x2DF8B7D`, hasta el final |

Cada registro son 26 B de entrada (`u64` recurso, **`u8` op en `+20`**, `u8`
tipo en `+25`; `+21`…`+23` son aspecto/color) seguidos de **208 B** de
metadatos adicionales (`m_sAdditionalMetaData`). Una entrada vacía es `FF` en los primeros 8 B. Las ranuras
lógicas son **0…186** en el banco 0 y **187…321** en el banco 1 (índice local
`slot − 187`). Los dos bancos comparten la ruta de escritura del reto.

`src/photo.cpp` entiende las dos versiones y los dos bancos. PokoEdit
**reinicia retos**: valida todas las coincidencias (recurso ocupado, op 1…127,
tipo 1/4, `u32(+16) == 0`, `u8(+24) == 0`) en ambos bancos, exige que los
208 B de metadatos adicionales estén a cero (si no, cancela el reinicio
entero), borra los primeros 26 B de cada referencia y el bit del historial de
`CMNDAT`; los 208 B, los descriptores, los JPEG, `RocketHouse` y los buffers
no se tocan. Al guardar se recomprime el payload entero y se conserva la cabecera.

- **Nombre del jugador**: 9 copias de 25 bytes UTF-8 con NUL, a partir de
  `PlayerNameOffset`. La primera no vacía es la activa. El editor exige
  terminador NUL y UTF-8 válido, y escribe el nombre nuevo en todas las copias
  que coincidan con el actual.
- **Inventario**: 130 estructuras de **5 bytes**:

  ```
  struct Item {          // 5 bytes
      u32 raw;           // bits 0..12  = item id (máscara 0x1FFF)
                         // bits 13..20 = color 1, o patrón + 31
                         // bits 21..25 = color 2 (máscara 0x03E00000)
                         // bits 26..30 = color 3 (máscara 0x7C000000)
      u8  count;         // 0..255
  };
  ```

  `raw == 0` o `id == 0` significa ranura vacía. Al crear un objeto nuevo,
  PokoHex marca `0x43` en `ObtainedItems[id]` (colección) para que aparezca.
  El save admite cantidades de 0 a 255, pero el editor solo edita **1..99**:
  una cantidad mayor ya guardada se conserva y se puede bajar, y `R3` pone 99.
- **Life Coins**: entero con signo de 32 bits. El juego lo muestra como moneda;
  PokoHex permite hasta 999.999 en sus pruebas. Nosotros avisaremos de que un
  valor absurdo puede romper la UI del juego; recomendado ≤ 9.999.999.

### Habitantes (2.0.1)

**1050 ranuras fijas de 374 bytes** desde el offset 0. Una ranura está vacía
cuando los bytes 1..16 son todos 0.

| Offset en la ranura | Tipo | Campo |
|---:|---|---|
| `0x11` | u16 | amistad (editable) |
| `0x13` | u16 | puntos de agradecimiento (solo lectura) |
| `0x15` | u8 | nivel de regalo recibido (solo lectura) |
| `0x16` | u8 | esperando regalo (solo lectura) |
| `0xC4` | u8 | conversación del nombre terminada (editable) |

La amistad no pasa de `max(170, valor actual, valor al abrir la ranura)`:
PokoHex limita el editor a 170 pero nunca baja el valor guardado, así que una
amistad mayor ya existente se conserva y se puede restaurar.

**Casas**: 21 bytes por habitante en `0x79824`, en el mismo orden que las
ranuras. `u8` tipo en `+0`, `u16` id único en `+1`, `u8` zona (`stage_id`) en
`+3`, `i16` bloque x/y/z en `+6`, `+8` y `+10`. Solo lectura.

### Habilidades y flags (2.0.1)

**Habilidades del jugador**: 696 bytes en `0x405047`:

| Offset relativo | Tamaño | Contenido |
|---:|---:|---|
| `0` | 512 B | 64 movimientos de 8 B; aprendido = bit 0 del byte `+4` |
| `512` | 8 B | anillo de movimientos (8 ids) |
| `520` | 128 B | reacciones; aprendida = bit 0 de cada byte |
| `648` | 48 B | anillo de reacciones: 24 pares (id, byte auxiliar) |

Los movimientos públicos son 1..6 y 10..13. Surf (10) y Planeo (11) exigen
además su permiso en el byte 7 de los flags (bit 0 y bit 1). Al aprender un
movimiento que puede ir al anillo se coloca en el primer hueco libre; al poner
en un hueco uno que ya estaba en otro, los dos huecos se intercambian. Las
reacciones mueven el par entero.

**Flags de funciones**: 32 bytes en `0x220F04`, 250 bits, solo se usan
**1..249**. Bit `indice`: byte `indice >> 3`, máscara `1 << (indice & 7)`.
Los flags de las habilidades:

| Byte | Máscara | Uso |
|---:|---:|---|
| 6 | `0x40` | absorción de líquidos |
| 7 | `0x01` / `0x02` | Surf / Planeo |
| 8 | `0x80` | mejora de comida de Follaje (1) |
| 9 | `0x02` / `0x01` | mejoras de comida 3 / 5 |
| 9 / 15 | `0x04` / `0x20` | mejora de comida de Golpe Roca (4) |
| 18 | `0x10` | Buceo |
| 19 | `0x02` | mejora de comida de Surf (10) |

### Catálogo (2.0.1)

| Tabla | Offset | Formato | Ids |
|---|---:|---|---|
| Pokédex | `0x426EFF` | 1 byte por id | 1..1023 |
| Hábitats | `0x4256FF` | 12 B por entrada | 1..511 |
| Recetas | `0x3FCB4C` | 6 B por fila | 1..1499 |
| Cocina | `0x3FEE74` | 1 byte por variante | variantes 1..100 |

- **Pokédex**: `(byte & 3) == 3` = registrado; si no, `bit 3 (0x08)` = visto.
  Completar pone la máscara `0x03`; «marcar visto», `0x08`.
- **Hábitats**: en el primer byte, bit 0 = descubierto, bit 1 = completo.
  Completar pone `0x03`; «marcar descubierto», `0x01`.
- **Recetas**: `u16` en `+2` es el orden aprendido y el byte `+4` con
  `bit 1 (0x02)` marca la receta como aprendida. Al desbloquear se sube el
  contador y la receta queda al final del orden (límite 65.535).
- **Cocina**: cada byte es una variante de la tabla de cocina
  (`catalogue_cooking.bin`); bit 0 = conocida. Un objeto (1..4599) está
  conocido si lo está **alguna** de sus variantes; al desbloquear se marca la
  primera.

### Pintura de objetos

Dentro del `u32 raw` de una ranura:

| Bits | Máscara | Significado |
|---:|---|---|
| 0..12 | `0x00001FFF` | id del objeto |
| 13..20 | `0x001FE000` | valor 1: color (0..31) o patrón + 31 |
| 21..25 | `0x03E00000` | color 2 (0..31) |
| 26..30 | `0x7C000000` | color 3 (0..31) |

En el valor 1, los valores 0..31 son el color 1 y **32..131** son los
estampados 1..100. Los flags de `item_paint.bin` mandan: los dos bits bajos son
el número de colores (0..3) y el bit 2 indica si admite estampado. Hay 18
colores (0 = por defecto) y 100 estampados. Al pintar un objeto nuevo también
se marca `0x43` en `ObtainedItems[id]`; si el byte de colección ya tenía valor,
se conserva.

### Fotos dentro de `CMNDAT.BIN`

- **Historial**: 128 bytes en `0x467E5E`, índices 1..127 (el 0 no se usa).
  `bit 0` de cada byte = reto completado. Reiniciar un reto lo borra.
- **Marcos y filtros**: 80 bytes después del historial (`0x467EDE`): 64
  marcos y 16 filtros, 1 byte cada uno, `bit 0` = desbloqueado. El marco y el
  filtro 0 siempre están desbloqueados. Solo lectura.

## `G00/SCSHDAT.BIN`

Cabecera de **0x40** bytes y payload **zlib** de exactamente **`0x2DE7603`**
bytes (48.133.635 B):

| Offset | Tipo | Valor |
|---:|---|---|
| `0x00` | u32 | magia `0x31227687` |
| `0x04` | u32 | versión `0x04000006` |
| `0x08` | u32 | tipo `0x40001` |
| `0x10` | i32 | longitud activa (cabecera + zlib) |
| `0x14`…`0x3F` | — | resto de cabecera, conservado |

Payload descomprimido:

| Offset | Tamaño | Contenido |
|---:|---:|---|
| `0` | 748 B | 187 tamaños por slot (`u32`: 28 bits bajos de tamaño, 4 altos a 0) |
| `748` | 4.862 B | 187 entradas de **26 bytes** |
| `5.610` | 8 B | `u64` con el tamaño del pool: 47.872.000 |
| `5.618` | 47.872.000 B | pool de imágenes: 187 × 256.000 B (JPEG) |
| — | 16 B | dos `u64` de cola (≤ 256.000 y = 256.000) |
| — | 256.001 B | resto del payload, que PokoHex no interpreta |

Entrada de 26 bytes: `u64` slot en `+0` (todo `0xFF` = vacía), **`u8` id del
reto (`op_id`) en `+20`** (`+21`…`+23` son aspecto/color), `u8` tipo en `+25`.
Una entrada se puede reiniciar si el tipo es 1 o 4, el `u32` de `+16` es 0 y
el byte `+24` es 0. El tamaño del
JPEG se lee de la palabra del slot (tabla del principio), no de la entrada; la
vista previa exige que el buffer empiece por `FF D8` y acabe en `FF D9`.

**Reiniciar un reto**: pone a `0xFF` los primeros 8 bytes de cada entrada del
reto (el resto a 0) y borra el `bit 0` de `PhotoHistory[op_id]` en
`CMNDAT.BIN`. Si alguna foto del reto no es reiniciable, no se cambia nada.
Al guardar se escriben **dos ficheros, en este orden**: primero `SCSHDAT.BIN`
y después `CMNDAT.BIN`; cada uno deja una copia suelta verificada en
`sdmc:/switch/PokoEdit/backups/` (`SCSHDAT-*.BIN` y `CMNDAT-*.BIN`). Antes de
tocar `SCSHDAT.BIN` se crea el **journal** `photo-pair-journal-<hash>.txt` en esa
misma carpeta (el hash identifica la carpeta del save, así que un journal de otra
carpeta no bloquea ni desbloquea esta; el antiguo `photo-pair-journal.txt` sin
hash bloquea todas las carpetas hasta borrarlo a mano); solo se borra cuando el par queda confirmado (CMNDAT guardado o
adoptado, o SCSHDAT devuelto y verificado). Si el proceso muere, un `bad_alloc`
escapa o el rollback no termina, el journal permanece: al abrir la carpeta
PokoEdit entra en modo recuperación y no deja editar ni guardar hasta restaurar
el par desde las copias y borrar el journal desde el PC. La recuperación exige
restaurar **ambos** ficheros de una copia coherente (un ZIP completo que contenga
`G00/CMNDAT.BIN` y `G00/SCSHDAT.BIN` con datos); no vale restaurar solo
`SCSHDAT.BIN`, solo `CMNDAT.BIN` ni un ZIP sin el par, porque el journal no sabe
en qué punto se interrumpió la transacción. Mientras el journal exista, Backups
rechaza los `CMNDAT` sueltos, los ZIP sin ambos ficheros y no se pueden crear ZIP
nuevos. Cierra el juego y FTP/MTP antes de guardar: la comprobación final no
puede impedir una escritura externa concurrente. Si falla `CMNDAT`,
la app comprueba en disco si sigue siendo el original, si ya es el nuevo fichero verificado o si
quedó en un estado desconocido: solo en el primer caso devuelve
`SCSHDAT` a su copia verificada (y lo dice); si el nuevo ya está promovido, lo
adopta como guardado; en cualquier otro caso no toca nada más, deja el journal,
bloquea la edición y pide restaurar el par desde las copias.

## Otros ficheros de la carpeta

- **`STGDATnn.BIN`**: mapas. El payload descomprimido ronda **138 MB**
  (`0x083FFDB8`); editarlos en un NRO exigiría mucha RAM y no hace falta para
  inventario/monedas. Se copian intactos.
- **`B00/`**: no se toca. Si el juego considera corrupto `G00`, puede caer en
  `B00`; por eso el backup se hace fuera de la carpeta del save.
- **`SCSHDAT.BIN`**: se trata arriba; solo se reinician retos (entradas y pool
  de fotos), no se editan imágenes, marcos ni filtros.

## Lo que ya está comprobado

`tools/pokopia_save.py` abre el save real y devuelve:

```
game version: 2.0.1
player      : 'matumow'
life coins  : 15700
inventory   : 36 non-empty slots of 130
  slot   0: id   64  x 36  baya safre
  ...
```

Fichero real: **51.933 bytes físicos**, **51.643 activos** (cabecera + zlib) y
**4.656.365 bytes** de payload descomprimido. La revisión de Codex Astra 6.2
confirmó el mismo tamaño leyendo el save en solo lectura.

El round-trip de escritura (descomprimir → modificar → recomprimir → releer)
se valida en PC con `tools/roundtrip_test.py`: cambia monedas, una cantidad y
**añade un objeto nuevo** (oro ×7 en una ranura vacía, con `ObtainedItems[113] =
0x43`) sobre una copia temporal del save real; relee y compara byte a byte.
Falta la prueba en consola.

El save de 3.0.0 (`testsave-v3`) devuelve `game version: 3.0.0`,
`player: 'matumow'`, `life coins: 78550` y **110 ranuras ocupadas**; el mismo
round-trip funciona con el layout nuevo. Los valores de control leídos con
`tools/pokopia_save.py` y con el comprobador de regiones (todo dentro del
payload `0x47BAA5`, sin solapes) son: **154 habitantes**, **122 bits de flags**,
14 movimientos, **25 reacciones** (incluidas las 14 nuevas, ids 117-130),
**136 hábitats**, **159 entradas de Pokédex**, **163 recetas**, **11 variantes de
cocina**, **639 objetos obtenidos** y **9 retos de foto** completados (ids 3, 7, 22, 26,
47, 48, 49, 61 y 64).

## Riesgos

1. **Nunca editar con el juego abierto**: el port escribe el save al guardar y
   al salir; hay que cerrar el juego antes de tocar la carpeta.
2. **Backup siempre**: el NRO copia `CMNDAT.BIN` (y `SCSHDAT.BIN` si se
   guardan fotos) a `/switch/PokoEdit/backups/` antes de escribir y verifica el
   resultado.
3. **Versiones**: 2.0.1 y 3.0.0 tienen offsets distintos; la app elige el
   layout por la versión del fichero y rechaza cualquier otra. 3.0.0 está
   soportado para `CMNDAT.BIN` y para reiniciar retos de `SCSHDAT.BIN` (no se
   editan imágenes, álbum ni los 208 B de metadatos). Los nombres de los
   objetos se extraen del archivo de idioma 3.0.0; los 2.080 ids que ese
   archivo deja vacíos (DLC ausente del dump y huecos) salen como `#ID`.
