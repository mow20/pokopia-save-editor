# Prueba en consola — 2026-12-06

Primera validación real del NRO en la cadena **v5 (kaiHEN 20261128.1)**.

## Build probado

- `PokoEdit.nro` v0.2.0
- 19.764.925 B
- SHA-256 `49D71A5CF1E43A8752EA6CC884172F7CA0DADCE5F48867E44568AC3CEE634855`
- Save: `sdmc:/nx2-relink/pokopia/save` (2.0.1), con backup manual previo en el PC.

## Resultado

| Prueba | Resultado |
|---|---|
| Arranque del NRO desde hbmenu | ✅ |
| Navegador de carpetas + apertura del save | ✅ |
| Cambiar la cantidad de un objeto existente | ✅ |
| Convertir una ranura vacía en un objeto (picker) | ✅ |
| Cambiar Life Coins | ✅ |
| Guardar (`+`) con backup de `CMNDAT.BIN` | ✅ |
| **Pokopia carga después de editar** | ✅ |
| Los cambios se ven correctamente en el juego | ✅ |

Esto valida en hardware:

- render SDL2/libounce y entrada en la cadena v5,
- lectura de `CMNDAT.BIN` (cabecera + zlib + offsets),
- escritura con backup, `.tmp`/`.old` y verificación,
- inventario (cantidad e ID nuevo) y monedas,
- que el juego acepta el save reescrito sin corrupción.

## Pendiente de probar en consola

- Backup completo `-` (ZIP de G00/B00/S00) y validación del ZIP en el PC.
- Nombre del jugador.
- Restauración: **no usar en este build**; los bloqueantes de la revisión de
  Codex Astra siguen abiertos y Opus 5.5 los está corrigiendo.
- Repetir edición + backup + restauración con el build corregido, sobre una
  copia desechable antes de la partida real.

## Pendiente 0.4.0

Build: `PokoEdit.nro` **0.4.0**, 19.994.301 B, SHA-256
`A2C6D78729334C74462D42CCCC2CE34BA6DD3AF683E7F2FFBC652D204FAD9CC8`.
Correcciones de la [revisión 5](REVIEW-5-ASTRA-2026-12-06.md#correcciones-040);
**sin probar en consola**. Siempre sobre una **copia desechable** del save
(otra carpeta, p. ej. `sdmc:/nx2-relink/pokopia/save-prueba`) y con copia en
el PC.

1. Arranque con táctil activado y con `touch=0` en `settings.ini`: la app abre
   en ambos casos; si el táctil falla, sale “no disponible” y queda en el log.
2. Guardar: editar monedas, guardar, comprobar en el juego. Editar el nombre a
   otro y volver al original: debe decir «Sin cambios que guardar» y no crear
   `CMNDAT-*.BIN`.
3. Mantener `R` en Backups y tocar/cambiar a Monedas: el valor no cambia hasta
   soltar y volver a pulsar.
4. Doble toque rápido en dos filas vecinas de Backups: solo selecciona.
5. `−` backup completo y `tools/verify_zip.py` en el PC.
6. Restaurar ese ZIP en la copia: la confirmación enseña la carpeta de destino
   y «CMNDAT.BIN actual»; completar y comparar **todos** los ficheros con el
   ZIP en el PC; cargar en el juego.
7. **No provocar cortes de corriente a propósito** para probar el journal:
   esos casos están cubiertos por los host tests (18 pasos × completar y
   deshacer). Si una restauración se corta sola: al abrir, el editor debe
   salir bloqueado y `X`/`−` rechazar el backup completo; completar o
   deshacer y comparar todos los ficheros en el PC.
8. Si algo falla: apagado duro, no reinicio de menú (regla 7).

## Conclusión

El camino de **edición y guardado** queda validado en consola para 2.0.1.
El riesgo restante está en la **restauración multifichero** y en los casos de
fallo de la SD, no en la edición de inventario/monedas.

## Pendiente 0.5.0

Build: `PokoEdit.nro` **0.5.0**, 20.055.741 B, SHA-256
`768C897A2FAFBDC860C0838866C9CA9EDA22CEB8CC80A0F5CE9EA76C8395CB6F`.
Correcciones de la [revisión 6](REVIEW-6-ASTRA-2026-12-06.md#correcciones-050);
**sin probar en consola**. Igual que en 0.4.0: siempre sobre una **copia
desechable** del save y con copia en el PC. Si hay un journal de 0.4.0
pendiente, resolverlo con 0.4.0 antes de cambiar de NRO.

1. Repetir los puntos 1–5 de 0.4.0.
2. Doble toque rápido sobre «A · restaurar…»: abre la confirmación pero no
   restaura; un toque nuevo sobre «A restaurar» sí.
3. Restaurar el ZIP recién hecho sin cambiar nada: debe decir «Nada que
   restaurar» y no crear otro `save-*.zip`.
4. Cambiar una zona en la copia (desde el PC), restaurar: solo se escribe ese
   fichero; comparar todos los ficheros con el ZIP en el PC; cargar en el
   juego.
5. Dejar un `CMNDAT.BIN.old` distinto en la copia y guardar con `+`: aviso de
   `.old` archivado y `CMNDAT-...-old.BIN` en `backups/`.
6. **No provocar cortes de corriente a propósito**: los cortes en el primer y
   en el segundo arranque están cubiertos por los host tests.
7. Si algo falla: apagado duro, no reinicio de menú (regla 7).

## Pendiente 0.6.0

Build: `PokoEdit.nro` **0.6.0**, 19.977.917 B, SHA-256
`FE19EDBDAF19497D5437CFBE180DCDD4E337C076827F8B5E0F2EB4ADF9ADB2B3`.
Diseño simple tras la [revisión 7](REVIEW-7-ASTRA-2026-12-06.md): sin journal;
`CMNDAT` en sitio y ZIP por dos renombrados de carpeta. **Sin probar en
consola**; en particular, el **renombrado de carpetas en `sdmc:`** no se ha
probado nunca en Switch 2. Siempre sobre una **copia desechable** del save
(p. ej. `sdmc:/nx2-relink/pokopia/save-prueba`) y con copia en el PC. Si
queda un `restore-journal.txt` de 0.4/0.5, resolverlo antes con esa versión
o desde el PC (0.6.0 bloquea la carpeta y no lo toca).

1. Repetir los puntos 1–5 de 0.4.0 (edición, guardado y backup `−`).
2. Restaurar un `CMNDAT-*.BIN` en la copia: aparece una copia nueva
   `CMNDAT-<fecha>.BIN` con el anterior, no queda `.tmp`/`.old`, el juego
   carga.
3. Restaurar el ZIP recién hecho sin cambiar nada: «Nada que restaurar», no
   aparece ninguna carpeta `-old` ni `.restored-`.
4. Cambiar algo en la copia y restaurar el ZIP: debe quedar
   `save-prueba-old-<fecha>` (la copia anterior, entera) y `save-prueba` con
   el contenido del ZIP; ninguna `save-prueba.restored-*`. Comparar en el PC
   todos los ficheros con el ZIP (`tools/verify_zip.py <zip> <carpeta>`);
   cargar en el juego; luego borrar `-old` a mano.
5. Si el renombrado falla en consola, el error enseña las rutas: no tocar
   nada más en la consola, apagado duro y arreglarlo desde el PC.
6. Si algo falla: apagado duro, no reinicio de menú (regla 7).

## Pendiente 0.7.0

Build: `PokoEdit.nro` **0.7.0**, 19.994.301 B, SHA-256
`7737CB590CB7522392CCFB2EA8C5B27C6E279554241A5FA2141A41306797855D`
(NACP 0.7.0). Correcciones finales sobre 0.6.0, sin journal ni restauración
multifichero en sitio. **Sin probar en consola.** Mismas condiciones que
0.6.0: copia desechable y copia en el PC.

1. Repetir los puntos 1–4 de 0.6.0. Al restaurar el ZIP, el modal debe salir
   **verde** («Hecho») y sugerir borrar `-old` solo tras comprobar Pokopia.
2. ZIP parcial (p. ej. uno sin manifiesto hecho a mano con solo
   `G00/CMNDAT.BIN` y `S00/`): la confirmación y el resultado avisan de que
   puede faltar alguna zona y de que lo anterior está en `-old`.
3. Táctil: con un dedo apoyado en la zona de la pista `A`, pulsar `A` en el
   mando para abrir la confirmación y soltar el dedo: **no** debe restaurar;
   un toque nuevo sí.
4. El estado **warning** (comprobación final que falla tras los renombrados)
   y los fallos de rollback del `CMNDAT` solo se han provocado en host tests:
   no intentar reproducirlos en consola.
5. Si algo falla: apagado duro, no reinicio de menú (regla 7).
