#!/usr/bin/env python3
"""
Smash Tennis (Europe) SNES ROM Asset Extractor & Decompressor Validator.

Verifies the LoROM image against its known SHA-256, implements and validates
the exact 65C816 VRAM/RAM decompressors ($80:9347 / $80:93DB / $80:9432 / $80:9305),
and extracts palettes, 2bpp/4bpp tile sheets, all 10 courts, uncompressed sprite
banks, player/court metadata, and SPC700 BRR audio samples into assets/extracted/.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import wave
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image

EXPECTED_ROM_SHA256 = "09fdef0c959e7275563f65d8267d95a20104f054e9438e9ac739ef7f46120a2d"
EXPECTED_ROM_SIZE = 0x100000  # 1 MiB, no 512-byte SMC header


def snes_to_offset(bank: int, addr: int) -> int:
    """Convert LoROM SNES address ($80..$9F or $00..$1F : $8000..$FFFF) to file offset."""
    if addr < 0x8000 or addr > 0xFFFF:
        raise ValueError(f"Invalid LoROM offset address: ${bank:02X}:{addr:04X}")
    bank_idx = bank & 0x7F
    if bank_idx >= 0x40:
        raise ValueError(f"Bank out of LoROM 1 MiB range: ${bank:02X}:{addr:04X}")
    return bank_idx * 0x8000 + (addr - 0x8000)


def offset_to_snes(offset: int) -> tuple[int, int]:
    """Convert ROM file offset to FastROM LoROM address ($80..$9F:$8000..$FFFF)."""
    return (0x80 + (offset // 0x8000), 0x8000 + (offset % 0x8000))


def decompress_lz_stream(rom: bytes, start_offset: int) -> tuple[bytes, int]:
    """
    Exact Python implementation of the Smash Tennis LZ/RLE decompressor
    ($80:9347 / $80:93DB / $80:9432 / $80:9305).

    Bitstream layout:
      - Read flag byte F. If F == 0x00 -> end of stream.
      - Repeat: bit = F & 1; F >>= 1; if F == 0 -> read next flag byte.
      - bit == 1 -> literal byte.
      - bit == 0 -> 2-byte back-reference (len_raw, disp_byte):
          count = 256 if len_raw == 0 else len_raw
          src = len(out) - (256 - disp_byte)
          copy count bytes sequentially (allowing RLE overlap).
    """
    out = bytearray()
    pos = start_offset
    while True:
        flags = rom[pos]
        pos += 1
        if flags == 0:
            break
        while True:
            bit = flags & 1
            flags >>= 1
            if flags == 0:
                break
            if bit:
                out.append(rom[pos])
                pos += 1
            else:
                len_raw = rom[pos]
                disp = rom[pos + 1]
                pos += 2
                count = 256 if len_raw == 0 else len_raw
                src = len(out) - (256 - disp)
                for _ in range(count):
                    out.append(out[src] if src >= 0 else 0)
                    src += 1
    return bytes(out), pos - start_offset


def bgr555_to_rgba(word: int, transparent: bool = False) -> tuple[int, int, int, int]:
    """Convert 15-bit SNES BGR555 word to 8-bit RGBA."""
    r5 = word & 0x1F
    g5 = (word >> 5) & 0x1F
    b5 = (word >> 10) & 0x1F
    r = (r5 << 3) | (r5 >> 2)
    g = (g5 << 3) | (g5 >> 2)
    b = (b5 << 3) | (b5 >> 2)
    a = 0 if transparent else 255
    return (r, g, b, a)


def read_cgram_words(rom: bytes, bank: int, addr: int, color_count: int) -> list[int]:
    off = snes_to_offset(bank, addr)
    return [rom[off + i * 2] | (rom[off + i * 2 + 1] << 8) for i in range(color_count)]


def decode_2bpp_tiles(data: bytes) -> np.ndarray:
    """Decode SNES 2bpp planar tiles -> uint8 array of shape (num_tiles, 8, 8)."""
    num_tiles = len(data) // 16
    tiles = np.zeros((num_tiles, 8, 8), dtype=np.uint8)
    raw = np.frombuffer(data[: num_tiles * 16], dtype=np.uint8).reshape(num_tiles, 8, 2)
    p0 = raw[:, :, 0]
    p1 = raw[:, :, 1]
    for bit in range(8):
        shift = 7 - bit
        tiles[:, :, bit] = ((p0 >> shift) & 1) | (((p1 >> shift) & 1) << 1)
    return tiles


def decode_4bpp_tiles(data: bytes) -> np.ndarray:
    """Decode SNES 4bpp planar tiles -> uint8 array of shape (num_tiles, 8, 8)."""
    num_tiles = len(data) // 32
    tiles = np.zeros((num_tiles, 8, 8), dtype=np.uint8)
    raw = np.frombuffer(data[: num_tiles * 32], dtype=np.uint8).reshape(num_tiles, 32)
    for y in range(8):
        p0 = raw[:, y * 2]
        p1 = raw[:, y * 2 + 1]
        p2 = raw[:, 16 + y * 2]
        p3 = raw[:, 16 + y * 2 + 1]
        for bit in range(8):
            shift = 7 - bit
            tiles[:, y, bit] = (
                ((p0 >> shift) & 1)
                | (((p1 >> shift) & 1) << 1)
                | (((p2 >> shift) & 1) << 2)
                | (((p3 >> shift) & 1) << 3)
            )
    return tiles


def save_rgba_bin(img: Image.Image, path: Path) -> None:
    """Write a minimal RGBA binary image (<u32 width><u32 height><RGBA8888 pixels>) for zero-dep C++/SDL2."""
    rgba = img.convert("RGBA")
    w, h = rgba.size
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(struct.pack("<II", w, h) + rgba.tobytes())


def render_tile_sheet(
    tiles: np.ndarray,
    palette_rgba: list[tuple[int, int, int, int]],
    cols: int = 16,
    transparent_zero: bool = False,
) -> Image.Image:
    """Render an array of (N, 8, 8) indexed tiles to a PNG sheet."""
    n = len(tiles)
    if n == 0:
        return Image.new("RGBA", (8, 8), (0, 0, 0, 0))
    rows = (n + cols - 1) // cols
    lut = np.array(palette_rgba, dtype=np.uint8)
    if transparent_zero:
        lut[0, 3] = 0
    canvas = np.zeros((rows * 8, cols * 8, 4), dtype=np.uint8)
    for idx in range(n):
        r, c = divmod(idx, cols)
        canvas[r * 8 : (r + 1) * 8, c * 8 : (c + 1) * 8] = lut[tiles[idx]]
    return Image.fromarray(canvas, "RGBA")


def render_palette_swatch(
    palettes: list[list[tuple[int, int, int, int]]], cell: int = 16
) -> Image.Image:
    """Render a grid of 16-color palettes as an RGBA PNG."""
    rows = len(palettes)
    cols = max((len(p) for p in palettes), default=16)
    canvas = np.zeros((rows * cell, cols * cell, 4), dtype=np.uint8)
    for r, pal in enumerate(palettes):
        for c, col in enumerate(pal):
            canvas[r * cell : (r + 1) * cell, c * cell : (c + 1) * cell] = col
    return Image.fromarray(canvas, "RGBA")


def render_bg_tilemap(
    vram_bytes: bytearray,
    cgram_words: list[int],
    map_word_addr: int,
    chr_word_addr: int,
    width_tiles: int,
    height_tiles: int,
    bpp: int = 4,
    large_tiles: bool = False,
    pal_offset: int = 0,
    transparent_zero: bool = True,
) -> Image.Image:
    """
    Render a SNES BG tilemap from simulated 64 KiB VRAM and 256-entry CGRAM.

    Supports 32x32, 64x32, 32x64, and 64x64 tilemap layouts and 8x8 or 16x16 tiles.
    """
    tile_bytes = 16 if bpp == 2 else 32
    chr_byte_base = chr_word_addr * 2
    chr_slice = bytes(vram_bytes[chr_byte_base:])
    tiles = decode_2bpp_tiles(chr_slice) if bpp == 2 else decode_4bpp_tiles(chr_slice)

    tile_px = 16 if large_tiles else 8
    out_w = width_tiles * tile_px
    out_h = height_tiles * tile_px
    canvas = np.zeros((out_h, out_w, 4), dtype=np.uint8)

    pal_stride = 4 if bpp == 2 else 16
    cgram_rgba = np.array(
        [bgr555_to_rgba(w, transparent=False) for w in cgram_words], dtype=np.uint8
    )

    # SNES multi-screen tilemap arrangement (32x32 blocks: TL, TR, BL, BR)
    blocks_x = max(1, width_tiles // 32)
    blocks_y = max(1, height_tiles // 32)
    map_byte_base = map_word_addr * 2

    for by in range(blocks_y):
        for bx in range(blocks_x):
            block_idx = by * blocks_x + bx
            block_off = map_byte_base + block_idx * 0x800
            for ty in range(min(32, height_tiles)):
                for tx in range(min(32, width_tiles)):
                    entry_off = block_off + (ty * 32 + tx) * 2
                    if entry_off + 1 >= len(vram_bytes):
                        continue
                    entry = vram_bytes[entry_off] | (vram_bytes[entry_off + 1] << 8)
                    tile_num = entry & 0x03FF
                    pal_num = (entry >> 10) & 0x07
                    x_flip = bool(entry & 0x4000)
                    y_flip = bool(entry & 0x8000)

                    pal_start = pal_offset + pal_num * pal_stride
                    pal_lut = cgram_rgba[pal_start : pal_start + pal_stride].copy()
                    if len(pal_lut) < pal_stride:
                        continue
                    if transparent_zero:
                        pal_lut[0, 3] = 0

                    gx = bx * 32 + tx
                    gy = by * 32 + ty

                    if not large_tiles:
                        if tile_num < len(tiles):
                            px = tiles[tile_num]
                            if x_flip:
                                px = px[:, ::-1]
                            if y_flip:
                                px = px[::-1, :]
                            canvas[gy * 8 : (gy + 1) * 8, gx * 8 : (gx + 1) * 8] = pal_lut[px]
                    else:
                        # SNES 16x16 tile layout: +0 (TL), +1 (TR), +16 (BL), +17 (BR)
                        sub_offsets = [(0, 0, 0), (1, 1, 0), (16, 0, 1), (17, 1, 1)]
                        for tdelta, sx, sy in sub_offsets:
                            sub_id = (tile_num + tdelta) & 0x03FF
                            if sub_id >= len(tiles):
                                continue
                            px = tiles[sub_id]
                            if x_flip:
                                px = px[:, ::-1]
                                dst_sx = 1 - sx
                            else:
                                dst_sx = sx
                            if y_flip:
                                px = px[::-1, :]
                                dst_sy = 1 - sy
                            else:
                                dst_sy = sy
                            dx = gx * 16 + dst_sx * 8
                            dy = gy * 16 + dst_sy * 8
                            canvas[dy : dy + 8, dx : dx + 8] = pal_lut[px]

    return Image.fromarray(canvas, "RGBA")


def composite_court(
    bg1_img: Image.Image,
    bg2_img: Image.Image,
    backdrop_rgba: tuple[int, int, int, int],
    color_math_halve: bool,
) -> Image.Image:
    """Composite SNES Mode 1 BG1 + BG2 over backdrop color (with optional Color Math halve)."""
    w, h = bg1_img.size
    base = np.zeros((h, w, 3), dtype=np.int16)
    base[:, :] = backdrop_rgba[:3]

    a1 = np.array(bg1_img, dtype=np.int16)
    a2 = np.array(bg2_img, dtype=np.int16)
    m1 = a1[:, :, 3] > 0
    m2 = a2[:, :, 3] > 0

    if color_math_halve:
        # Subscreen = BG2 over backdrop, Main = BG1; Color Math: (Main + Sub) >> 1 where BG1 non-transparent
        sub = base.copy()
        sub[m2] = a2[m2, :3]
        out = sub.copy()
        out[m1] = np.clip((a1[m1, :3] + sub[m1]) >> 1, 0, 255)
    else:
        # Standard priority: BG2 behind BG1
        out = base.copy()
        out[m2] = a2[m2, :3]
        out[m1] = a1[m1, :3]

    rgba = np.dstack([out.astype(np.uint8), np.full((h, w), 255, dtype=np.uint8)])
    return Image.fromarray(rgba, "RGBA")


def validate_decompressors(rom: bytes) -> dict[str, Any]:
    """Validate $80:9347 / $80:9305 against $98:E0D4 and every call site in the ROM."""
    off_e0d4 = snes_to_offset(0x98, 0xE0D4)
    dec_e0d4, comp_e0d4 = decompress_lz_stream(rom, off_e0d4)
    assert comp_e0d4 == 1966, f"Expected 1966 compressed bytes for $98:E0D4, got {comp_e0d4}"
    assert len(dec_e0d4) == 3072, f"Expected 3072 decompressed bytes for $98:E0D4, got {len(dec_e0d4)}"

    vram_calls = []
    pos = 0
    pat_vram = bytes([0x22, 0x47, 0x93, 0x80])
    while True:
        idx = rom.find(pat_vram, pos)
        if idx < 0:
            break
        pos = idx + 1
        cb, ca = offset_to_snes(idx)
        tail11 = rom[idx - 11 : idx]
        tail6 = rom[idx - 6 : idx]
        db = None
        if (
            len(tail11) == 11
            and tail11[0] == 0xF4
            and tail11[1] == tail11[2]
            and tail11[3] == 0xAB
            and tail11[4] == 0xAB
            and tail11[5] == 0xA2
            and tail11[8] == 0xA0
        ):
            db = tail11[1]
            src_x = tail11[6] | (tail11[7] << 8)
            vram_y = tail11[9] | (tail11[10] << 8)
        elif len(tail6) == 6 and tail6[0] == 0xA2 and tail6[3] == 0xA0:
            # Search backwards up to 48 bytes for pea BB_BB; plb; plb
            win = rom[max(0, idx - 48) : idx]
            for k in range(len(win) - 5, -1, -1):
                if win[k] == 0xF4 and win[k + 1] == win[k + 2] and win[k + 3] == 0xAB and win[k + 4] == 0xAB:
                    db = win[k + 1]
                    break
            src_x = tail6[1] | (tail6[2] << 8)
            vram_y = tail6[4] | (tail6[5] << 8)
        else:
            raise RuntimeError(f"Unmatched JSL $80:9347 pattern at ${cb:02X}:{ca:04X}")

        assert db is not None and db >= 0x80 and src_x >= 0x8000
        dec, clen = decompress_lz_stream(rom, snes_to_offset(db, src_x))
        vram_calls.append(
            {
                "caller": f"${cb:02X}:{ca:04X}",
                "source": f"${db:02X}:{src_x:04X}",
                "vram_word": f"0x{vram_y:04X}",
                "compressed_bytes": clen,
                "decompressed_bytes": len(dec),
            }
        )

    assert len(vram_calls) == 115, f"Expected 115 JSL $80:9347 calls, found {len(vram_calls)}"

    ram_calls = []
    pos = 0
    pat_ram = bytes([0x22, 0x05, 0x93, 0x80])
    while True:
        idx = rom.find(pat_ram, pos)
        if idx < 0:
            break
        pos = idx + 1
        cb, ca = offset_to_snes(idx)
        ram_calls.append(f"${cb:02X}:{ca:04X}")
    assert len(ram_calls) == 28, f"Expected 28 JSL $80:9305 calls, found {len(ram_calls)}"

    return {
        "e0d4_compressed_bytes": comp_e0d4,
        "e0d4_decompressed_bytes": len(dec_e0d4),
        "e0d4_sha256": hashlib.sha256(dec_e0d4).hexdigest(),
        "vram_call_count": len(vram_calls),
        "ram_call_count": len(ram_calls),
        "vram_calls": vram_calls,
        "ram_callers": ram_calls,
    }


def extract_players(rom: bytes, out_dir: Path) -> list[dict[str, Any]]:
    """Extract all 26 player structs ($81:8000) and 24 dual-palette pairs ($99:8D94 & $99:9094)."""
    # Known English names matching the 20 playable Smash Tennis (Europe) roster slots
    # (0..11 women / 12..19 men in ROM index order; exact screen mapping verified separately).
    table_off = snes_to_offset(0x81, 0x8000)
    ptrs = [rom[table_off + i * 2] | (rom[table_off + i * 2 + 1] << 8) for i in range(26)]

    pal_a_off = snes_to_offset(0x99, 0x8D94)
    pal_b_off = snes_to_offset(0x99, 0x9094)
    all_palettes_rgba: list[list[tuple[int, int, int, int]]] = []
    pal_records = []
    for p_idx in range(24):
        words_a = [
            rom[pal_a_off + p_idx * 32 + c * 2] | (rom[pal_a_off + p_idx * 32 + c * 2 + 1] << 8)
            for c in range(16)
        ]
        words_b = [
            rom[pal_b_off + p_idx * 32 + c * 2] | (rom[pal_b_off + p_idx * 32 + c * 2 + 1] << 8)
            for c in range(16)
        ]
        rgba_a = [bgr555_to_rgba(w, transparent=(c == 0)) for c, w in enumerate(words_a)]
        rgba_b = [bgr555_to_rgba(w, transparent=(c == 0)) for c, w in enumerate(words_b)]
        all_palettes_rgba.append([bgr555_to_rgba(w, False) for w in words_a])
        all_palettes_rgba.append([bgr555_to_rgba(w, False) for w in words_b])
        pal_records.append(
            {
                "palette_id": p_idx,
                "bgr555_primary": [f"0x{w:04X}" for w in words_a],
                "bgr555_secondary": [f"0x{w:04X}" for w in words_b],
                "rgba_primary": rgba_a,
                "rgba_secondary": rgba_b,
            }
        )

    render_palette_swatch(all_palettes_rgba).save(
        out_dir / "graphics" / "palettes" / "players_palettes.png"
    )

    players = []
    for idx, ptr in enumerate(ptrs):
        ro = snes_to_offset(0x81, ptr)
        rec = rom[ro : ro + 0x37]
        pal_id = rec[12]
        players.append(
            {
                "index": idx,
                "rom_ptr": f"$81:{ptr:04X}",
                "name_tile_words_hex": rec[0:8].hex(),
                "sex": "male" if rec[8] == 1 else "female",
                "sex_raw": rec[8],
                "body_sheet": rec[9],
                "handedness": "left" if rec[10] == 1 else "right",
                "handedness_raw": rec[10],
                "size_flag": rec[11],
                "palette_id": pal_id,
                "speed_x_raw": rec[13],
                "speed_y_raw": rec[14],
                "raw_bytes_0f_2a": list(rec[0x0F:0x2B]),
                "stats_2b_2f": list(rec[0x2B:0x30]),
                "extra_30_36": list(rec[0x30:0x37]),
                "palette_primary_rgba": pal_records[pal_id]["rgba_primary"]
                if pal_id < len(pal_records)
                else None,
                "palette_secondary_rgba": pal_records[pal_id]["rgba_secondary"]
                if pal_id < len(pal_records)
                else None,
            }
        )

    (out_dir / "metadata" / "players.json").write_text(
        json.dumps({"players": players, "palettes": pal_records}, indent=2),
        encoding="utf-8",
    )
    return players


def extract_courts(rom: bytes, out_dir: Path) -> list[dict[str, Any]]:
    """
    Extract all 10 courts from $82:C3A2 (VRAM tiles, BG1/BG2 tilemaps, CGRAM palettes,
    and bounce/restitution constants $0166/$0168).
    """
    # Exact court definitions directly read from $82:C3D7..$82:C8C3
    court_specs = [
        {
            "id": 0,
            "label": "court_00_resort",
            "setup_addr": "$82:C3D7",
            "ppu_cfg": "$82:C3B6",
            "color_math_halve": False,
            "bounce_h_0166": 0x00CF,
            "bounce_v_0168": 0x00B3,
            "spc_block": "$9D:E204",
            "backdrop": (0x90, 0xFFFD),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x87F1, 0x60),
            "vram_7000": (0x96, 0xED87),
            "vram_2c00": (0x99, 0xFA64),
            "vram_0000": (0x93, 0x8000),
            "vram_3000": (0x98, 0x8A6D),
            "vram_4000": (0x98, 0xC11B),
            "singles_patch": (0x9A, 0x9492),
        },
        {
            "id": 1,
            "label": "court_01_stadium",
            "setup_addr": "$82:C481",
            "ppu_cfg": "$82:C3C1",
            "color_math_halve": True,
            "bounce_h_0166": 0x00D4,
            "bounce_v_0168": 0x00A6,
            "spc_block": "$9D:E875",
            "backdrop": (0x91, 0xFFF5),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x8BB1, 0x60),
            "vram_7000": (0x99, 0xB2DA),
            "vram_2c00": (0x99, 0xBACC),
            "vram_0000": (0x92, 0xAEC8),
            "vram_3000": (0x98, 0x8000),
            "vram_4000": (0x93, 0xF922),
            "singles_patch": (0x9A, 0x9410),
        },
        {
            "id": 2,
            "label": "court_02_temple",
            "setup_addr": "$82:C577",
            "ppu_cfg": "$82:C3B6",
            "color_math_halve": False,
            "bounce_h_0166": 0x00CC,
            "bounce_v_0168": 0x00AB,
            "spc_block": "$9E:A74F",
            "backdrop": (0x91, 0xFFF3),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x8A31, 0x60),
            "vram_7000": (0x97, 0xDDB1),
            "vram_2c00": (0x9A, 0x9010),
            "vram_0000": (0x90, 0x8000),
            "vram_3000": (0x97, 0x9E3A),
            "vram_4000": (0x98, 0xD12D),
            "singles_patch": (0x9A, 0x91F2),
        },
        {
            "id": 3,
            "label": "court_03_beach",
            "setup_addr": "$82:C621",
            "ppu_cfg": "$82:C3CC",
            "color_math_halve": True,
            "bounce_h_0166": 0x00B3,
            "bounce_v_0168": 0x0080,
            "spc_block": "$9E:E110",
            "backdrop": (0x91, 0xFFED),
            "cgram_00": (0x9A, 0x95D6, 0x20),
            "cgram_40": (0x9A, 0x8971, 0x60),
            "vram_7000": (0x96, 0xA77F),
            "vram_2c00": (0x99, 0xED28),
            "vram_0000": (0x94, 0xA92E),
            "vram_3000": (0x98, 0xB8D3),
            "vram_4000": (0x97, 0xF3A4),
            "singles_patch": (0x9A, 0x8DF1),
        },
        {
            "id": 4,
            "label": "court_04_mountain",
            "setup_addr": "$82:C6E3",
            "ppu_cfg": "$82:C3B6",
            "color_math_halve": False,
            "bounce_h_0166": 0x00E6,
            "bounce_v_0168": 0x00C0,
            "spc_block": "$9E:E39C",
            "backdrop": (0x91, 0xFFEF),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x88B1, 0x60),
            "vram_7000": (0x95, 0xB130),
            "vram_2c00": (0x99, 0xFDEE),
            "vram_0000": (0x91, 0xB3ED),
            "vram_3000": (0x98, 0x9467),
            "vram_4000": (0x97, 0xD265),
            "singles_patch": (0x9A, 0x9306),
        },
        {
            "id": 5,
            "label": "court_05_grass",
            "setup_addr": "$82:C78D",
            "ppu_cfg": "$82:C3B6",
            "color_math_halve": False,
            "bounce_h_0166": 0x00D9,
            "bounce_v_0168": 0x0099,
            "spc_block": "$9F:928D",
            "backdrop": (0x91, 0xFFF1),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x85B1, 0x60),
            "vram_7000": (0x95, 0x98E0),
            "vram_2c00": (0x99, 0xFCD0),
            "vram_0000": (0x91, 0x8000),
            "vram_3000": (0x96, 0x8000),
            "vram_4000": (0x98, 0x9E2C),
            "singles_patch": (0x9A, 0x8EAE),
        },
        {
            "id": 6,
            "label": "court_06_hard",
            "setup_addr": "$82:C7DC",
            "ppu_cfg": "$82:C3B6",
            "color_math_halve": False,
            "bounce_h_0166": 0x00D4,
            "bounce_v_0168": 0x00AB,
            "spc_block": "$9F:928D",
            "backdrop": (0x90, 0xFFF9),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x8731, 0x60),
            "vram_7000": (0x95, 0x98E0),
            "vram_2c00": (0x99, 0xFCD0),
            "vram_0000": (0x91, 0x8000),
            "vram_3000": (0x96, 0x8000),
            "vram_4000": (0x98, 0x9E2C),
            "singles_patch": (0x9A, 0x8EAE),
        },
        {
            "id": 7,
            "label": "court_07_clay",
            "setup_addr": "$82:C82A",
            "ppu_cfg": "$82:C3B6",
            "color_math_halve": False,
            "bounce_h_0166": 0x00CC,
            "bounce_v_0168": 0x00A6,
            "spc_block": "$9F:928D",
            "backdrop": (0x90, 0xFFFB),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x8671, 0x60),
            "vram_7000": (0x95, 0x98E0),
            "vram_2c00": (0x99, 0xFCD0),
            "vram_0000": (0x91, 0x8000),
            "vram_3000": (0x96, 0x8000),
            "vram_4000": (0x98, 0x9E2C),
            "singles_patch": (0x9A, 0x8EAE),
        },
        {
            "id": 8,
            "label": "court_08_grass_alt",
            "setup_addr": "$82:C7B5",
            "ppu_cfg": "$82:C3B6",
            "color_math_halve": False,
            "bounce_h_0166": 0x00D9,
            "bounce_v_0168": 0x0099,
            "spc_block": "$9F:928D",
            "backdrop": (0x91, 0xFFF1),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x8C71, 0x60),
            "vram_7000": (0x95, 0x98E0),
            "vram_2c00": (0x99, 0xFCD0),
            "vram_0000": (0x91, 0x8000),
            "vram_3000": (0x96, 0x8000),
            "vram_4000": (0x98, 0x9E2C),
            "singles_patch": (0x9A, 0x8EAE),
        },
        {
            "id": 9,
            "label": "court_09_hard_alt",
            "setup_addr": "$82:C803",
            "ppu_cfg": "$82:C3B6",
            "color_math_halve": False,
            "bounce_h_0166": 0x00D4,
            "bounce_v_0168": 0x00AB,
            "spc_block": "$9F:928D",
            "backdrop": (0x90, 0xFFF9),
            "cgram_00": (0x9A, 0x9616, 0x20),
            "cgram_40": (0x9A, 0x8D31, 0x60),
            "vram_7000": (0x95, 0x98E0),
            "vram_2c00": (0x99, 0xFCD0),
            "vram_0000": (0x91, 0x8000),
            "vram_3000": (0x96, 0x8000),
            "vram_4000": (0x98, 0x9E2C),
            "singles_patch": (0x9A, 0x8EAE),
        },
    ]

    courts_dir = out_dir / "graphics" / "courts"
    extracted_meta = []

    for spec in court_specs:
        vram = bytearray(65536)
        for vram_key, word_addr in [
            ("vram_7000", 0x7000),
            ("vram_2c00", 0x2C00),
            ("vram_0000", 0x0000),
            ("vram_3000", 0x3000),
            ("vram_4000", 0x4000),
        ]:
            b, a = spec[vram_key]
            dec, _ = decompress_lz_stream(rom, snes_to_offset(b, a))
            byte_addr = word_addr * 2
            vram[byte_addr : byte_addr + len(dec)] = dec

        # Build 256-word CGRAM
        cgram = [0] * 256
        b0, a0, cnt0 = spec["cgram_00"]
        cgram[0:cnt0] = read_cgram_words(rom, b0, a0, cnt0)
        b1, a1, cnt1 = spec["cgram_40"]
        cgram[0x20 : 0x20 + cnt1] = read_cgram_words(rom, b1, a1, cnt1)
        bd_b, bd_a = spec["backdrop"]
        bd_off = snes_to_offset(bd_b, bd_a)
        cgram[0] = rom[bd_off] | (rom[bd_off + 1] << 8)
        backdrop_rgba = bgr555_to_rgba(cgram[0], transparent=False)

        bg1_doubles = render_bg_tilemap(
            vram, cgram, map_word_addr=0x3000, chr_word_addr=0x0000,
            width_tiles=64, height_tiles=64, bpp=4, large_tiles=False
        )
        bg2_img = render_bg_tilemap(
            vram, cgram, map_word_addr=0x2C00, chr_word_addr=0x7000,
            width_tiles=32, height_tiles=32, bpp=4, large_tiles=True
        )
        comp_doubles = composite_court(bg1_doubles, bg2_img, backdrop_rgba, spec["color_math_halve"])

        # Apply singles line patch ($82:C8D6: 0x80 bytes -> 0x33A0, 0x80 bytes -> 0x37A0)
        sb, sa = spec["singles_patch"]
        patch_bytes, _ = decompress_lz_stream(rom, snes_to_offset(sb, sa))
        vram_singles = bytearray(vram)
        if len(patch_bytes) >= 0x100:
            vram_singles[0x33A0 * 2 : 0x33A0 * 2 + 0x80] = patch_bytes[0:0x80]
            vram_singles[0x37A0 * 2 : 0x37A0 * 2 + 0x80] = patch_bytes[0x80:0x100]
        bg1_singles = render_bg_tilemap(
            vram_singles, cgram, map_word_addr=0x3000, chr_word_addr=0x0000,
            width_tiles=64, height_tiles=64, bpp=4, large_tiles=False
        )
        comp_singles = composite_court(bg1_singles, bg2_img, backdrop_rgba, spec["color_math_halve"])

        cdir = courts_dir / spec["label"]
        cdir.mkdir(parents=True, exist_ok=True)
        bg1_doubles.save(cdir / "bg1_doubles_512.png")
        bg1_singles.save(cdir / "bg1_singles_512.png")
        bg2_img.save(cdir / "bg2_512.png")
        comp_doubles.save(cdir / "composite_doubles_512.png")
        comp_singles.save(cdir / "composite_singles_512.png")
        save_rgba_bin(comp_doubles, out_dir / "raw" / "courts" / f"{spec['label']}_doubles.rgba")
        save_rgba_bin(comp_singles, out_dir / "raw" / "courts" / f"{spec['label']}_singles.rgba")

        # Save OBJ tiles loaded at VRAM $4000 (umpire, linesmen, ball/net extras)
        obj_bytes = bytes(vram[0x8000:0xA000])
        obj_tiles = decode_4bpp_tiles(obj_bytes)
        obj_pal = [bgr555_to_rgba(w, transparent=(i == 0)) for i, w in enumerate(cgram[0:16])]
        render_tile_sheet(obj_tiles, obj_pal, cols=16, transparent_zero=True).save(
            cdir / "obj_4000.png"
        )

        # Save CGRAM BG palettes 0..7
        bg_pals = [
            [bgr555_to_rgba(cgram[p * 16 + c], False) for c in range(16)] for p in range(8)
        ]
        render_palette_swatch(bg_pals).save(cdir / "palettes_bg.png")

        extracted_meta.append(
            {
                "id": spec["id"],
                "label": spec["label"],
                "setup_addr": spec["setup_addr"],
                "ppu_cfg": spec["ppu_cfg"],
                "color_math_halve": spec["color_math_halve"],
                "bounce_h_0166": spec["bounce_h_0166"],
                "bounce_v_0168": spec["bounce_v_0168"],
                "spc_block": spec["spc_block"],
                "backdrop_bgr555": f"0x{cgram[0]:04X}",
                "backdrop_rgba": backdrop_rgba,
            }
        )

    (out_dir / "metadata" / "courts.json").write_text(
        json.dumps(extracted_meta, indent=2), encoding="utf-8"
    )
    return extracted_meta


def extract_fonts_ui_and_sprites(rom: bytes, out_dir: Path) -> None:
    """Extract the $98:E0D4 2bpp font, ball sprites ($81:8D85), and uncompressed player sprite banks."""
    # 1. $98:E0D4 2bpp HUD/Font tiles
    font_bytes, _ = decompress_lz_stream(rom, snes_to_offset(0x98, 0xE0D4))
    font_tiles = decode_2bpp_tiles(font_bytes)
    font_pal = [(0, 0, 0, 0), (248, 248, 248, 255), (168, 168, 168, 255), (40, 40, 40, 255)]
    font_img = render_tile_sheet(font_tiles, font_pal, cols=16, transparent_zero=False)
    font_img.save(out_dir / "graphics" / "font_98E0D4.png")
    save_rgba_bin(
        render_tile_sheet(font_tiles, font_pal, cols=16, transparent_zero=True),
        out_dir / "raw" / "font_98E0D4.rgba",
    )

    # 2. Ball sprites referenced by $81:8D85 (22 frames of 32 bytes each)
    p0_words = read_cgram_words(rom, 0x99, 0x9094, 16)
    p0_rgba = [bgr555_to_rgba(w, transparent=(i == 0)) for i, w in enumerate(p0_words)]
    ball_tbl_off = snes_to_offset(0x81, 0x8D85)
    ball_bytes = bytearray()
    for i in range(22):
        ptr = rom[ball_tbl_off + i * 2] | (rom[ball_tbl_off + i * 2 + 1] << 8)
        if 0x8000 <= ptr < 0xFFF0:
            bo = snes_to_offset(0x81, ptr)
            ball_bytes.extend(rom[bo : bo + 32])
    ball_tiles = decode_4bpp_tiles(bytes(ball_bytes))
    ball_img = render_tile_sheet(ball_tiles, p0_rgba, cols=11, transparent_zero=True)
    ball_img.save(out_dir / "graphics" / "sprites" / "ball_818D85.png")
    save_rgba_bin(ball_img, out_dir / "raw" / "ball_818D85.rgba")

    # 3. Uncompressed 4bpp sprite banks ($86, $87, $89..$8F)
    for bank in [0x86, 0x87, 0x89, 0x8A, 0x8B, 0x8C, 0x8D, 0x8E, 0x8F]:
        off = snes_to_offset(bank, 0x8000)
        bank_data = rom[off : off + 0x8000]
        tiles = decode_4bpp_tiles(bank_data)
        sheet = render_tile_sheet(tiles, p0_rgba, cols=16, transparent_zero=True)
        sheet.save(out_dir / "graphics" / "sprites" / f"bank_{bank:02X}_4bpp.png")
        save_rgba_bin(sheet, out_dir / "raw" / "sprites" / f"bank_{bank:02X}_4bpp.rgba")

    # Export court-00 OBJ sheet (umpire, shadows, linesmen, ball) as raw RGBA too
    court0_obj = Image.open(out_dir / "graphics" / "courts" / "court_00_resort" / "obj_4000.png")
    save_rgba_bin(court0_obj, out_dir / "raw" / "court0_obj_4000.rgba")

    # 4. Court zone lookup table ($80:C33E: 88 rows x 80 bytes for z=168..342) and $80:F6E2 gimmick maps
    zone_off = snes_to_offset(0x80, 0xC33E)
    zone_rows, zone_cols = 88, 80
    zone_bytes = rom[zone_off : zone_off + zone_rows * zone_cols]
    (out_dir / "metadata" / "court_zones_80C33E.bin").write_bytes(zone_bytes)
    # Render mirrored 160x88 visualization of court zones
    zone_arr = np.frombuffer(zone_bytes, dtype=np.uint8).reshape(zone_rows, zone_cols)
    full_zone = np.hstack([zone_arr, zone_arr[:, ::-1]])
    zone_vis = np.zeros((zone_rows, zone_cols * 2, 4), dtype=np.uint8)
    zone_vis[:, :, 3] = 255
    zone_vis[(full_zone & 0x06) == 0x06] = [180, 40, 40, 255]   # OUT
    zone_vis[(full_zone & 0x06) == 0x04] = [200, 160, 40, 255]  # DOUBLES ALLEY
    zone_vis[(full_zone & 0x06) == 0x02] = [60, 160, 60, 255]   # BACKCOURT IN
    zone_vis[(full_zone & 0x06) == 0x00] = [60, 180, 200, 255]  # SERVICE BOX IN
    zone_vis[(full_zone & 0x10) != 0] = [255, 255, 255, 255]    # LINE
    Image.fromarray(zone_vis, "RGBA").save(out_dir / "graphics" / "courts" / "court_zones_lut.png")

    gimmick_ptrs = [(0x9A, 0x90B9), (0x9A, 0x938E), (0x99, 0xF2F1), (0x9A, 0x915C), (0x9A, 0x8411), (0x9A, 0x8F64)]
    gimmicks = bytearray()
    for gb, ga in gimmick_ptrs:
        gdec, _ = decompress_lz_stream(rom, snes_to_offset(gb, ga))
        gimmicks.extend(gdec[:4096])
    (out_dir / "metadata" / "gimmick_maps_80F6E2.bin").write_bytes(bytes(gimmicks))

    # 5. Export compact STSP binary pack with all 26 players, 24 dual-palettes,
    # all 90 animations ($80:9487), OAM layouts, and sprite CHR banks $86..$8F.
    export_player_sprites_bin(rom, out_dir / "metadata" / "player_sprites.bin")


def export_player_sprites_bin(rom: bytes, path: Path) -> None:
    """Export ROM-exact player records, dual palettes, 90 animations, OAM layouts, and $86..$8F banks."""
    # Players ($81:8000)
    ptbl = snes_to_offset(0x81, 0x8000)
    player_structs = bytearray()
    for idx in range(26):
        ptr = rom[ptbl + idx * 2] | (rom[ptbl + idx * 2 + 1] << 8)
        rec = rom[snes_to_offset(0x81, ptr) : snes_to_offset(0x81, ptr) + 0x37]
        head_flag = 1 if rec[8] != 0 else 0
        player_structs.extend(
            struct.pack(
                "<BBBBBBBBB3B5B3B",
                idx,
                rec[8],
                rec[9],
                head_flag,
                rec[10],
                rec[11],
                rec[12],
                rec[13],
                rec[14],
                0,
                0,
                0,
                rec[0x2B],
                rec[0x2C],
                rec[0x2D],
                rec[0x2E],
                rec[0x2F],
                rec[0x30],
                rec[0x31],
                rec[0x32],
            )
        )

    # 24 dual palettes ($99:8D94 head/racket, $99:9094 body)
    pal_bytes = bytearray()
    for p_idx in range(24):
        for base_addr in (0x8D94, 0x9094):
            off = snes_to_offset(0x99, base_addr) + p_idx * 32
            for c in range(16):
                w = rom[off + c * 2] | (rom[off + c * 2 + 1] << 8)
                pal_bytes.extend(bgr555_to_rgba(w, transparent=(c == 0)))

    # 6 body offsets ($81:A22F)
    a22f_off = snes_to_offset(0x81, 0xA22F)
    body_offsets = [
        (rom[a22f_off + i * 4] | (rom[a22f_off + i * 4 + 1] << 8))
        | ((rom[a22f_off + i * 4 + 2] | (rom[a22f_off + i * 4 + 3] << 8)) << 16)
        for i in range(6)
    ]

    # 90 animations ($80:9487)
    anim_tbl = snes_to_offset(0x80, 0x9487)
    anim_headers = bytearray()
    frame_parts_bin = bytearray()
    oam_quads_bin = bytearray()
    total_frames = 0
    total_oam = 0

    for anim_idx in range(90):
        anim_ptr = rom[anim_tbl + anim_idx * 2] | (rom[anim_tbl + anim_idx * 2 + 1] << 8)
        ao = snes_to_offset(0x80, anim_ptr)
        nf = rom[ao] | (rom[ao + 1] << 8)
        dur = rom[ao + 2] | (rom[ao + 3] << 8)
        lp = rom[ao + 4] | (rom[ao + 5] << 8)
        anim_headers.extend(struct.pack("<HHHH", nf, dur, lp, total_frames))

        for fi in range(nf):
            fptr = rom[ao + 6 + fi * 2] | (rom[ao + 6 + fi * 2 + 1] << 8)
            fo = snes_to_off_80(fptr)
            for p in range(3):
                pp = rom[fo + p * 2] | (rom[fo + p * 2 + 1] << 8)
                po = snes_to_off_80(pp)
                dma_m = rom[po]
                chr_i = rom[po + 1]
                oam_p = rom[po + 2] | (rom[po + 3] << 8)
                part_dx = struct.unpack("<h", rom[po + 4 : po + 6])[0]
                part_dy = struct.unpack("<h", rom[po + 6 : po + 8])[0]

                if dma_m < 4:
                    part_type = 0
                    to = snes_to_offset(0x80, 0xBE7F) + chr_i * 3
                elif dma_m < 10:
                    part_type = 1
                    to = snes_to_offset(0x80, 0xC00B) + chr_i * 3
                else:
                    part_type = 2
                    to = snes_to_offset(0x80, 0xC2DE) + chr_i * 3
                base24 = rom[to] | (rom[to + 1] << 8) | (rom[to + 2] << 16)

                oo = snes_to_off_80(oam_p)
                cnt = rom[oo] | (rom[oo + 1] << 8)
                first_oam = total_oam
                for ti in range(cnt):
                    tx = struct.unpack("<h", rom[oo + 2 + ti * 6 : oo + 4 + ti * 6])[0]
                    ty = struct.unpack("<h", rom[oo + 4 + ti * 6 : oo + 6 + ti * 6])[0]
                    ta = rom[oo + 6 + ti * 6] | (rom[oo + 7 + ti * 6] << 8)
                    tnum = ta & 0xFF
                    flags = (1 if (ta & 0x4000) else 0) | (2 if (ta & 0x8000) else 0)
                    oam_quads_bin.extend(struct.pack("<hhBBBB", tx, ty, tnum, flags, 0, 0))
                    total_oam += 1

                frame_parts_bin.extend(
                    struct.pack(
                        "<BBBBhhIHH",
                        dma_m,
                        chr_i,
                        part_type,
                        0,
                        part_dx,
                        part_dy,
                        base24,
                        first_oam,
                        cnt,
                    )
                )
            total_frames += 1

    # Contiguous ROM banks $86..$8F (file offsets 0x30000..0x7FFFF = 327,680 bytes)
    chr_banks = rom[0x30000:0x80000]

    header = struct.pack(
        "<4sIIIII",
        b"STSP",
        1,
        26,
        90,
        total_frames,
        total_oam,
    )
    payload = bytearray()
    payload.extend(header)
    payload.extend(player_structs)
    payload.extend(pal_bytes)
    payload.extend(struct.pack("<6I", *body_offsets))
    payload.extend(anim_headers)
    payload.extend(frame_parts_bin)
    payload.extend(oam_quads_bin)
    payload.extend(chr_banks)

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(payload))


def snes_to_off_80(addr: int) -> int:
    return snes_to_offset(0x80, addr)

    # 4. Title / Attract / Character Select / Debug UI sheets (raw decoded CHR sheets + screens)
    ui_dir = out_dir / "graphics" / "ui"
    ui_dir.mkdir(parents=True, exist_ok=True)

    # Character Select ($82:B858): CGRAM $95:8000 (128 colors), VRAM $93:ADDA (0x0000), $99:DF25 (0x3000), $93:DB2A (0x5000)
    # Plus $92:8000 (0x0000), $99:DC76 (0x3000), $91:E632 (0x5000)
    cs_cgram = read_cgram_words(rom, 0x95, 0x8000, 128) + read_cgram_words(rom, 0x91, 0xFFCD, 16)
    cs_cgram += [0] * (256 - len(cs_cgram))
    cs_pal0 = [bgr555_to_rgba(w, transparent=(i == 0)) for i, w in enumerate(cs_cgram[:16])]
    for name, b, a in [
        ("title_sprites_99F90F", 0x99, 0xF90F),
        ("title_bg1_95F59E", 0x95, 0xF59E),
        ("title_bg_pal_998000", 0x99, 0x8000),
        ("charselect_a_chr_93ADDA", 0x93, 0xADDA),
        ("charselect_a_bg2_93DB2A", 0x93, 0xDB2A),
        ("charselect_b_chr_928000", 0x92, 0x8000),
        ("charselect_b_bg2_91E632", 0x91, 0xE632),
        ("tournament_chr_90C1FF", 0x90, 0xC1FF),
        ("sprites_common_94D0AF", 0x94, 0xD0AF),
    ]:
        dec, _ = decompress_lz_stream(rom, snes_to_offset(b, a))
        tiles = decode_4bpp_tiles(dec)
        render_tile_sheet(tiles, cs_pal0 if "charselect" in name else p0_rgba, cols=16, transparent_zero=True).save(
            ui_dir / f"{name}.png"
        )


def decode_brr_sample(spc_ram: dict[int, int], start_addr: int, loop_addr: int) -> tuple[bytes, int, bool]:
    """
    Decode a SNES SPC700 BRR (Bit Rate Reduction) ADPCM sample to 16-bit signed PCM.
    Each BRR block is 9 bytes (1 header byte + 8 bytes of 16 4-bit nibbles = 16 samples).
    """
    pcm = bytearray()
    addr = start_addr
    s1 = 0  # y[n-1]
    s2 = 0  # y[n-2]
    loop_sample_idx = -1
    looped = False

    def clamp16(v: int) -> int:
        if v > 32767:
            return 32767
        if v < -32768:
            return -32768
        return v

    def clip15(v: int) -> int:
        # SNES DSP 15-bit wrap then sign-extend to 16-bit
        v = ((v + 0x4000) & 0x7FFF) - 0x4000
        return v

    for _block_guard in range(4096):
        if addr == loop_addr:
            loop_sample_idx = len(pcm) // 2
        if addr not in spc_ram:
            break
        hdr = spc_ram[addr]
        shift = (hdr >> 4) & 0x0F
        filt = (hdr >> 2) & 0x03
        loop_flag = bool(hdr & 0x02)
        end_flag = bool(hdr & 0x01)
        if loop_flag:
            looped = True

        for i in range(8):
            b = spc_ram.get(addr + 1 + i, 0)
            for nib_raw in ((b >> 4) & 0x0F, b & 0x0F):
                nib = nib_raw - 16 if nib_raw >= 8 else nib_raw
                if shift <= 12:
                    samp = (nib << shift) >> 1
                else:
                    samp = -2048 if nib < 0 else 0

                if filt == 1:
                    samp += s1 + ((-s1) >> 4)
                elif filt == 2:
                    samp += (s1 << 1) + ((-((s1 << 1) + s1)) >> 5) - s2 + (s2 >> 4)
                elif filt == 3:
                    samp += (s1 << 1) + ((-(s1 + (s1 << 2) + (s1 << 3))) >> 6) - s2 + (((s2 << 1) + s2) >> 4)

                samp = clamp16(samp)
                samp = clip15(samp) * 2
                s2 = s1
                s1 = samp >> 1
                pcm.extend(struct.pack("<h", clamp16(samp)))

        addr += 9
        if end_flag:
            break

    return bytes(pcm), loop_sample_idx, looped


def extract_spc700_audio(rom: bytes, out_dir: Path) -> dict[str, Any]:
    """Parse all 14 SPC700 IPL audio blocks and decode all BRR samples into .wav files."""
    audio_dir = out_dir / "audio"
    wav_dir = audio_dir / "wav"
    chunks_dir = audio_dir / "spc_chunks"
    wav_dir.mkdir(parents=True, exist_ok=True)
    chunks_dir.mkdir(parents=True, exist_ok=True)

    spc_blocks = [
        ("00_main_driver", 0x9A, 0xC000, None),
        ("01_match_base_sfx", 0x9A, 0xDDE6, None),
        ("02_menu_base_sfx", 0x9B, 0xF5B8, None),
        ("03_seq_9B_E1E2", 0x9B, 0xE1E2, None),
        ("04_seq_9D_A684", 0x9D, 0xA684, None),
        ("05_seq_9D_CD8C", 0x9D, 0xCD8C, None),
        ("06_court0_resort", 0x9D, 0xE204, "01_match_base_sfx"),
        ("07_court1_stadium", 0x9D, 0xE875, "01_match_base_sfx"),
        ("08_court2_temple", 0x9E, 0xA74F, "01_match_base_sfx"),
        ("09_court3_beach", 0x9E, 0xE110, "01_match_base_sfx"),
        ("10_court4_mountain", 0x9E, 0xE39C, "01_match_base_sfx"),
        ("11_court5_9_park", 0x9F, 0x928D, "01_match_base_sfx"),
        ("12_seq_9F_C2D9", 0x9F, 0xC2D9, None),
        ("13_seq_9F_D6E7", 0x9F, 0xD6E7, None),
    ]

    parsed_rams: dict[str, dict[int, int]] = {}
    manifest_blocks = []

    for name, bank, addr, parent in spc_blocks:
        pos = snes_to_offset(bank, addr)
        ram: dict[int, int] = dict(parsed_rams[parent]) if parent and parent in parsed_rams else {}
        chunks_meta = []
        block_raw_dir = chunks_dir / name
        block_raw_dir.mkdir(parents=True, exist_ok=True)

        while True:
            length = rom[pos] | (rom[pos + 1] << 8)
            dest = rom[pos + 2] | (rom[pos + 3] << 8)
            pos += 4
            if length == 0:
                entry = dest
                break
            data = rom[pos : pos + length]
            pos += length
            for k, val in enumerate(data):
                ram[dest + k] = val
            chunks_meta.append({"dest": f"0x{dest:04X}", "length": length})
            (block_raw_dir / f"chunk_{dest:04X}_{length:04X}.bin").write_bytes(data)

        parsed_rams[name] = ram

        # Decode any BRR sample directory entries present in 0x1C00..0x1CFF
        decoded_samples = []
        seen_addrs = set()
        for slot in range(64):
            d_addr = 0x1C00 + slot * 4
            if not all((d_addr + k) in ram for k in range(4)):
                continue
            s_addr = ram[d_addr] | (ram[d_addr + 1] << 8)
            l_addr = ram[d_addr + 2] | (ram[d_addr + 3] << 8)
            if s_addr in (0x0000, 0xFFFF) or s_addr not in ram:
                continue
            # For court blocks, only decode extra slots (>= 32) or unique addresses to avoid duplicating match_base
            if parent and slot < 32:
                continue
            if (s_addr, l_addr) in seen_addrs:
                continue
            seen_addrs.add((s_addr, l_addr))

            pcm, loop_samp, looped = decode_brr_sample(ram, s_addr, l_addr)
            if len(pcm) == 0:
                continue
            wav_name = f"{name}_slot{slot:02d}_0x{s_addr:04X}.wav"
            with wave.open(str(wav_dir / wav_name), "wb") as wf:
                wf.setnchannels(1)
                wf.setsampwidth(2)
                wf.setframerate(32000)
                wf.writeframes(pcm)
            decoded_samples.append(
                {
                    "slot": slot,
                    "start_addr": f"0x{s_addr:04X}",
                    "loop_addr": f"0x{l_addr:04X}",
                    "looped": looped,
                    "loop_sample": loop_samp,
                    "sample_count": len(pcm) // 2,
                    "wav": wav_name,
                }
            )

        manifest_blocks.append(
            {
                "name": name,
                "snes_addr": f"${bank:02X}:{addr:04X}",
                "entry": f"0x{entry:04X}",
                "chunks": chunks_meta,
                "decoded_samples": decoded_samples,
            }
        )

    manifest = {"sample_rate_hz_base": 32000, "blocks": manifest_blocks}
    (audio_dir / "audio_manifest.json").write_text(
        json.dumps(manifest, indent=2), encoding="utf-8"
    )
    return manifest


def main() -> None:
    parser = argparse.ArgumentParser(description="Extract Smash Tennis SNES ROM assets.")
    parser.add_argument(
        "--rom",
        type=Path,
        default=Path("rom/Smash_Tennis_(Europe).sfc"),
        help="Path to Smash Tennis (Europe).sfc",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=Path("assets/extracted"),
        help="Output directory for extracted assets",
    )
    args = parser.parse_args()

    rom = args.rom.read_bytes()
    if len(rom) != EXPECTED_ROM_SIZE:
        raise SystemExit(f"Unexpected ROM size {len(rom)} != {EXPECTED_ROM_SIZE}")
    sha256 = hashlib.sha256(rom).hexdigest()
    if sha256 != EXPECTED_ROM_SHA256:
        raise SystemExit(f"SHA-256 mismatch: {sha256} != {EXPECTED_ROM_SHA256}")

    for sub in ["metadata", "graphics/palettes", "graphics/courts", "graphics/sprites", "graphics/ui", "audio"]:
        (args.out / sub).mkdir(parents=True, exist_ok=True)

    validation = validate_decompressors(rom)
    (args.out / "metadata" / "rom_manifest.json").write_text(
        json.dumps({"rom_sha256": sha256, "rom_size": len(rom), "validation": validation}, indent=2),
        encoding="utf-8",
    )
    players = extract_players(rom, args.out)
    courts = extract_courts(rom, args.out)
    extract_fonts_ui_and_sprites(rom, args.out)
    audio = extract_spc700_audio(rom, args.out)

    total_wavs = sum(len(b["decoded_samples"]) for b in audio["blocks"])
    print(f"ROM verified: {sha256}")
    print(
        f"$98:E0D4 validated: {validation['e0d4_compressed_bytes']} -> "
        f"{validation['e0d4_decompressed_bytes']} bytes (sha256={validation['e0d4_sha256'][:12]}...)"
    )
    print(f"Decompression check: {validation['vram_call_count']}/115 VRAM calls, {validation['ram_call_count']} RAM callers")
    print(f"Extracted: {len(players)} player records, {len(courts)} courts, {total_wavs} BRR->WAV audio samples -> {args.out}")


if __name__ == "__main__":
    main()
