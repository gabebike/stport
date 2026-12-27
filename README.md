# Smash Tennis (SNES -> Native PC Port)

Port nativo en C/C++ (SDL2 + CMake) del juego **Smash Tennis** (SNES, Namco, PAL), construido mediante ingeniería inversa y extracción directa de assets del ROM `Smash_Tennis_(Europe).sfc`.

## Identidad del ROM verificado

- **SHA-256**: `09fdef0c959e7275563f65d8267d95a20104f054e9438e9ac739ef7f46120a2d`
- **Tamaño**: `1,048,576` bytes (`0x100000`, 1 MiB, sin cabecera SMC)
- **Título interno (`0x7FC0`)**: `SMASH TENNIS         `
- **Mapeo (`0x7FD5`)**: `0x30` (LoROM + FastROM, 32 bancos de 32 KiB: `$80:8000`–`$9F:FFFF`)
- **Tipo de cartucho (`0x7FD6`)**: `0x00` (solo ROM, sin SRAM ni coprocesadores)
- **Región (`0x7FD9`)**: `0x02` (Europa / PAL)
- **Desarrollador (`0x7FDA`)**: `0xAF` (Namco)
- **Checksum (`0x7FDC..0x7FDF`)**: complemento `0x4207`, checksum `0xBDF8`
- **Vectores**: `RESET` `$00:8000`, `NMI` `$00:8276`, `IRQ` `$00:82C5`, `COP/BRK/ABORT` `$00:81E0`

## Estructura del proyecto

- `rom/Smash_Tennis_(Europe).sfc`: ROM local de entrada (ignorado en `.gitignore`).
- [docs/rom_map.md](docs/rom_map.md): mapa técnico verificado con `rizin 0.9.1` (descompresores, paletas, pistas, sprites, física y protocolo SPC700).
- [tools/extract_assets.py](tools/extract_assets.py): validador del descompresor (`$80:9347` / `$80:9305`) y extractor de gráficos (pistas 512x512, fuente `$98:E0D4`, bancos de sprites 4bpp), tablas de jugadores/zonas, paletas y samples BRR/WAV SPC700.
- [CMakeLists.txt](CMakeLists.txt) y `src/`: port nativo en C++20 + SDL2 (`assets`, `sim`, `render`, `audio`).

## Extracción de assets y compilación (Windows / MinGW-w64 + Ninja)

```powershell
python tools/extract_assets.py --rom "rom/Smash_Tennis_(Europe).sfc" --out assets/extracted
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
.\build\smash_tennis.exe
```

## Controles (Partido base 1P vs CPU)

- **Movimiento / Apuntado**: Flechas o `WASD`
- **Saque / Drive**: `Z` o `Espacio` (pulsar una vez para lanzar el toss, otra para golpear)
- **Slice / Cortada**: `X`
- **Globo (Lob)**: `C`
- **Smash**: `V`
- **Pistas (`0..9`)**: `1..0` o `[` / `]`
- **Cambiar jugadores**: `F1` / `F2` (J1) y `F3` / `F4` (CPU/J2)
- **Modo Demo CPU vs CPU**: `F5`
- **Líneas Singles / Doubles**: `Tab`
- **Reiniciar partido**: `R` | **Salir**: `Esc`
