# Mapa técnico verificado de `Smash_Tennis_(Europe).sfc`

Todos los datos de este documento fueron observados directamente mediante `rizin 0.9.1` y análisis de entropía sobre:
- Archivo: `Smash_Tennis_(Europe).sfc`
- Ruta local actual del ROM subido: `C:/Users/gab3/.gemini/antigravity/brain/a4de8c85-ecea-4c41-ae2b-5705308dbf7e/.user_uploaded/media_1796873343673_09534034.sfc`
- Tamaño: `1,048,576` bytes (`0x100000`, 1 MiB, sin cabecera SMC de 512 bytes)
- SHA-256: `09fdef0c959e7275563f65d8267d95a20104f054e9438e9ac739ef7f46120a2d`

---

## 1. Mapeo y cabecera SNES (`0x7FC0` / `$00:FFC0`)

- **Modo de mapeo (`0x7FD5`)**: `0x30` — **LoROM + FastROM** (`$420D = 0x01` activado en `RESET`).
  - 32 bancos de 32 KiB (`0x8000` bytes cada uno): `rom_80` (`$80:8000`–`$80:FFFF`) hasta `rom_9f` (`$9F:8000`–`$9F:FFFF`), reflejados en `$00:8000`–`$1F:FFFF`.
- **Tipo de cartucho (`0x7FD6`)**: `0x00` (solo ROM, sin SRAM ni coprocesador adicional).
- **ROM / RAM (`0x7FD7..0x7FD8`)**: `0x0A` (1024 KiB) / `0x00` (0 KiB).
- **Región / Desarrollador (`0x7FD9..0x7FDA`)**: `0x02` (Europa / PAL) / `0xAF` (Namco).
- **Checksum (`0x7FDC..0x7FDF`)**: complemento `0x4207`, checksum `0xBDF8`.
- **Vectores**:
  - `RESET`: `$00:8000`
  - `NMI`: `$00:8276`
  - `IRQ`: `$00:82C5`
  - `COP / BRK / ABORT`: `$00:81E0`

---

## 2. Arranque, bucle principal e interrupciones (banco `$80` / `$81`)

### `RESET` (`$80:8000`)
- Cambia a modo nativo 65C816 (`clc; xce`), `sep #0x20; rep #0x10`, `DBR=0x00`, `D=0x0000`.
- Activa FastROM (`$420D = 1`), fuerza blank (`$2100 = 0x8F`, sombra `$96 = 0x8F`), pila en `$1FFF`.
- Comprueba firma de arranque en caliente en `$7F:FFF0` frente a `$80:8151` (`"No.022235NAKA-P"`, 15 bytes) y checksum en `$7E:8000`.
- Inicializa PPU (`$80:8D8D` con tabla `$80:AB4B`), limpia VRAM/OAM/CGRAM por DMA.
- Descomprime tiles iniciales desde `$98:E0D4` a VRAM `$6200` mediante `$80:9347`.
- Sube el driver de audio SPC700 desde `$9A:C000` mediante `$80:8A05`.
- Lee `$213F & 0x10` (bit PAL/NTSC en PPU2 `STAT78`): guarda resultado en `$0104`, selecciona estado inicial `$00 = 0x000A` (PAL) o `$00 = 0x0028` (NTSC), y salta al bucle principal `$80:8811`.

### Bucle principal (`$80:8811`)
1. Espera flag de NMI `$0E != 0`, incrementa contadores `$0A` / `$0C`.
2. Procesa entrada de controles (`$80:8858`) sobre `$60..$67` hacia recién pulsados (`$68..$6F`), auto-repeat (`$70..$77`), soltados (`$78..$7F`) y estado previo (`$88..$8F`).
3. Si `$C8 == 0`:
   - Llama `$81:8A57` (limpia buffer OAM `$0500` y tabla alta `$0700` cuando `$B8 == 0`).
   - Si `$BA != 0`, llama `$81:8A1A`: itera 10 slots de entidad/tarea de 256 bytes (`$1000..$19FF`, paso `0x100`), incrementando `$1006,x` y llamando a `(0x1000,x)`, y al terminar llama `$81:B9B4`.
   - Llama `$80:8895`: despachador `jmp ($889A,x)` indexado por `$00`.
4. Llama `$80:8B0B` (actualización de audio / SPC700).
5. Si `$00:FFF0 != 0`, llama `$80:EFEE`.
6. Limpia `$0E = 0` y repite.

### `NMI` (`$80:8276`) e `IRQ` (`$80:82C5`)
- `NMI`: actualiza `$4200`, `$2100`, `$2132`, `$2106`, ejecuta DMA de CGRAM (`$0300` usando rango `$BC..$BE`), DMA de OAM (`$0500`, `0x220` bytes), procesa hasta 4 slots de cola VRAM (`$100E + 0/0x100/0x200/0x300` en `$80:83D8`) y copia scroll BG1/BG2/BG3 (`$A2..$B7 -> $210D..$2112`) + lectura de mandos/Multi5 (`$80:86DA`).
- `IRQ`: lee `$4211` y despacha vía puntero indirecto `($0008,x)`.

---

## 3. Compresión de gráficos / datos VRAM y WRAM (`$80:9347`, `$80:93DB`, `$80:9432`, `$80:9305`)

Verificado instrucción a instrucción y contrastado byte a byte contra `$98:E0D4` (1,966 bytes comprimidos -> 3,072 bytes / 192 tiles 2bpp) y contra las 115 llamadas `JSL $80:9347` y 28 llamadas `JSL $80:9305` del ROM:

- **Entrada `$80:9347`**: escribe palabras de 16 bits a VRAM (`$2118`/`$2119`) desde `[DBR:X]` hacia dirección VRAM `Y` (115 sitios de llamada).
- **Entrada `$80:93DB`**: escribe solo bytes altos de VRAM (`$2119`), usando `Y` como dirección word VRAM inicial.
- **Entrada `$80:9432`**: escribe solo bytes bajos de VRAM (`$2118`, `stz $2115`), usando `Y` como dirección word VRAM inicial.
- **Entrada `$80:9305`**: descomprime a WRAM (`[A:Y]` -> `[DBR:X]`, 28 sitios de llamada; por ejemplo tablas de pistas `$7E:9000`, buffers `$7E:2000`/`$7F:0000` y parches singles/doubles).
- **Formato del bitstream**:
  - Lee un byte de flags `F`. Si `F == 0x00`, termina.
  - Desplaza `F` a la derecha (`lsr`). Cuando el resultado pasa a ser `0x00`, termina este grupo y lee el siguiente byte de flags (el bit `1` más significativo actúa como bit centinela; un flag completo `0x80..0xFF` codifica 7 operaciones en bits `0..6`).
  - **Bit = `1`**: lee 1 byte literal y lo escribe en la salida.
  - **Bit = `0`**: back-reference de 2 bytes `(len_raw, disp_byte)`:
    - `count = 256` si `len_raw == 0`, si no `len_raw`.
    - Lee `count` bytes desde `out_pos - (256 - disp_byte)` (lectura secuencial, permitiendo solapamientos tipo RLE).

---

## 4. Audio SPC700 (`$80:8A05`, `$80:8A4A`, `$80:8A9C`, `$80:8918`, `$9A:C000`)

- `$80:8A9C` implementa el protocolo IPL estándar (`$BBAA` en `$2140/$2141`) cargando el driver principal SPC700 desde `$9A:C000` (offset de archivo `0x0D4000`, entry `0x0800`, 5,073 bytes de código en `0x0800`, tabla DIR `0x1C00`).
- `$80:8A4A` (34 llamadas `JSL`) carga bancos dinámicos SPC700 de música, SFX y samples BRR (14 bloques IPL únicos en `$9A:C000`, `$9A:DDE6` con 32 samples BRR base de partido en `0x2000`, `$9B:F5B8` con 24 samples BRR de menú/título, `$9B:E1E2`, `$9D:A684`, `$9D:CD8C`, bloques de pista `$9D:E204`..`$9F:928D` con slots extra en `0x1C80`/`0xA380`, `$9F:C2D9` y `$9F:D6E7`).
- `$80:8A76` envía el modo mono/estéreo (`0x81` o `0x82`) según el bit 0 de `$7E:FFF2`.
- `$80:8918` / `$80:8935` / `$80:8956`: API de envío de comandos/IDs de música (guardando pista en `$0102`) mediante handshake sobre `$2140`.

---

## 5. Tabla de estados, PPU, CGRAM y Pistas (`$80:88C4`, `$80:8DB0`, `$82:C3A2`)

- `0x008088C4..0x00808914`: 21 trampolines `jml` (de 4 bytes cada uno, estados `0x00` a `0x28` de 2 en 2):
  - Estado `0x0A` (`$80:88D8`, arranque PAL): `jml $82:A251`
  - Estado `0x28` (`$80:8914`, arranque NTSC): `jml $82:A482`
  - Destinos de escena en bancos `$80`, `$82` y `$83` (`$82:A5A9`, `$82:B858`, `$82:C107`, `$82:C2B9`, `$83:8000`, `$80:EEBE`, `$83:86E1`, `$83:8FA2`, `$83:96D3`, `$80:F671`, `$82:A36E`, `$82:ED22`, `$82:F00A`, `$82:C11E`).
- `$80:8DB0` (56 llamadas `JSL`): cargador de paletas CGRAM (copia `A` colores BGR555 desde `[DBR:X]` hacia `$0300 + Y`, actualizando rango sucio `$BC..$BE`).
- `$82:C1C6` configura PPU de partido en **Modo 1** (`$2105 = 0x29`: BG1 8x8 4bpp tilemap 64x64 en VRAM `$3000` / tiles `$0000`, BG2 16x16 4bpp tilemap 32x32 en VRAM `$2C00` / tiles `$7000`, BG3 2bpp en VRAM `$6800` / tiles `$5000`, OBJ base `$4000` con `$2101 = 0x02`).
- `$82:C3A2` (tabla de salto de 10 pistas `0..9`, indexada por `$012E`):
  - `0..4`: pistas únicas (Resort `$82:C3D7` `$0166=0xCF/$0168=0xB3`, Stadium `$82:C481` `0xD4/0xA6` con Color Math `$2131=0x31`, Temple `$82:C577` `0xCC/0xAB`, Beach `$82:C621` `0xB3/0x80` con IRQ de agua `$82:868C` y Color Math `$2131=0x71`, Mountain `$82:C6E3` `0xE6/0xC0`).
  - `5..9`: variantes sobre geometría común con cambio de paleta y restitución (`Grass 0xD9/0x99`, `Hard 0xD4/0xAB`, `Clay 0xCC/0xA6` y variantes alt).
  - `$82:C8D6` parchea las filas `0x33A0`/`0x37A0` del tilemap BG1 cuando `$0106 == 0` (Singles vs Doubles).

---

## 6. Jugadores, Sprites, Balística y Tablas Clave

- **26 registros de jugadores (`$81:8000`)**: `$80:8F50` copia `0x800` bytes de `$81:8000` hacia `$7E:8000`. La tabla de punteros apunta a 26 estructuras de 55 bytes (`0x37`): sexo (`+0x08`, `1=hombre`, `0=mujer`), tipo de cuerpo/cabeza (`+0x09` -> `$81:A22F`), mano (`+0x0A`, `0=diestro`, `1=zurdo`), tamaño (`+0x0B`), índice de paleta (`+0x0C`), velocidades base (`+0x0D/+0x0E`, `<< 4`) y estadísticas (`+0x2B..+0x36`).
- **24 paletas duales de jugador (`$99:8D94` y `$99:9094`)**: cargadas por `$81:A442` hacia los slots OBJ (`0x0180/0x01A0`, `0x0100/0x0120`, `0x01C0/0x01E0`, `0x0140/0x0160`).
- **Sprites sin comprimir en bancos `$86, $87, $89..$8F`**:
  - `$81:8AB8` / `$81:8B16` / `$81:8B42` / `$81:8B6B` resuelven 3 partes OAM por jugador desde las tablas 24-bit `$80:BE7F`, `$80:C00B` y `$80:C2DE` (offsets lineales + `0x800000`), y la cola VRAM de NMI (`$80:83D8` / `$80:8411`) hace DMA hacia VRAM OBJ `$4000/$4200/$4400/$4600`.
  - `$81:8D85` apunta a los 22 sprites 4bpp (32 bytes c/u) de la pelota; `$81:B9E1` ensambla el metasprite OAM del jugador y asigna prioridad `0x3000` frente a la red en banda `Y = [0x00F8, 0x0120)`.
- **Física de pelota y zonas de pista (`$81:922D`, `$81:9775`, `$81:98A7`)**:
  - `$81:922D`: gravedad dual `$0126` (ascenso `G1`) / `$012A` (descenso `G2`) sobre velocidad vertical 24-bit `$1426..$1428` y escalado por profundidad Z (`<0xC8: 0xCC`, `<0xF0: 0xD9`, `<0x118: 0xE6`, `<0x140: 0xF3`, `/256`).
  - `$81:9775`: colisión con la red (`Z = 0xF9/0xF5`, altura `< 0x10`, ancho X `[0x80..0x180)` en singles y `[0x68..0x198)` en doubles).
  - `$81:98A7`: consulta la matriz de eventos especiales 64x64 (`$7E:9000` vía `$80:F6E2`) y la tabla exacta de zonas de pista `$80:C33E` (88 filas x 80 bytes simétricos para `Z = 168..342`, `X_sym = 96..255`).
- **Cadenas de diagnóstico / editores**:
  - `0x0086C5` / `0x0087DC`: `NINTENDO SHVC MULTI5 BIOS Ver1.00` (soporte multitap).
  - `0x00F9B5`: etiquetas de zonas/eventos de pista (`SERVICE ZONE`, `SINGLES IN`, `DOUBLES IN`, `OUT`, `MIZU TAMARI`, `MIZU SHIBUKI`, `GORO`, `LINE IN !`, `LINE OUT`).
  - `0x018DB5`: estados/patrones de jugador (`SENSYU`, `KYOUTUU`, `VOLLEY (L)`, `L-VOLLEY`, `H-VOLLEY`, `SMASH`, `SERVICE`).
  - `0x028614`: atributos (`FEMALE/MALE`, `RIGHT/LEFT`, `FORE/BACK`, `LARGE/SMALL`) y `0x028D50`: `SUPER FAMILY TENNIS PLAYER DATA EDITOR VER 0.96`.
  - `0x0388A1`: `NAMCO SMASH TENNIS DEBUG MODE` (`PLAYER PATTERN TEST`, `BALL PARAMETER TEST`, `TOURNAMENT DISP CHECK`, `COURT CHECK`).
