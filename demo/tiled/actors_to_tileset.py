#!/usr/bin/env python3
"""Render the actor spawn tileset for Tiled's object layers.

Reads the raw sprite CHR and palette straight from the source tree (no build,
no Pillow) and writes tilesheets/actors.png + actors.tsx:
    tile 0  PlayerSpawn, player 1 -- facing right (as drawn)
    tile 1  PlayerSpawn, player 2 -- mirrored, facing left
Each sprite is 8x16 mode: the .chr holds left column (top, bottom) then right.
"""

from __future__ import annotations

import re
import struct
import zlib
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
DEMO = SCRIPT_DIR.parent
REPO = DEMO.parent

# (chr file, palette symbol in colours.cpp, mirrored, tile class, properties)
ACTORS = [
    ("chr/assets/sprites/player/player_standing.chr", "maryColors", False, "PlayerSpawn", {"player": 1}),
    ("chr/assets/sprites/player/player_standing.chr", "maryColors", True,  "PlayerSpawn", {"player": 2}),
]
TILE = 16


def nes_rgb() -> list[int]:
    from metatiles_to_tileset import parse_nes_rgb   # its own fallback if video.cpp moves
    return parse_nes_rgb(REPO / "src/SDL3/video.cpp")


def palette(symbol: str) -> list[int]:
    src = (DEMO / "src/graphics/colours.cpp").read_text()
    m = re.search(rf"{symbol}\s*\[\s*\d*\s*\]\s*=\s*\{{([^}}]*)\}}", src)
    if not m:
        raise SystemExit(f"{symbol} not found in colours.cpp")
    return [int(v, 0) for v in m.group(1).split(",") if v.strip()]


def decode_tile(data: bytes, i: int) -> list[list[int]]:
    lo, hi = data[i * 16:i * 16 + 8], data[i * 16 + 8:i * 16 + 16]
    return [[((lo[y] >> (7 - x)) & 1) | (((hi[y] >> (7 - x)) & 1) << 1) for x in range(8)] for y in range(8)]


def actor_pixels(chr_path: Path, mirrored: bool) -> list[list[int]]:
    data = chr_path.read_bytes()
    px = [[0] * TILE for _ in range(TILE)]
    for col in range(2):
        for half in range(2):
            t = decode_tile(data, col * 2 + half)
            for y in range(8):
                for x in range(8):
                    px[half * 8 + y][col * 8 + x] = t[y][x]
    return [row[::-1] for row in px] if mirrored else px


def write_png(path: Path, rows: list[bytes], w: int, h: int) -> None:
    def chunk(tag: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    raw = b"".join(b"\x00" + r for r in rows)
    path.write_bytes(b"\x89PNG\r\n\x1a\n"
                     + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw, 9))
                     + chunk(b"IEND", b""))


def main() -> None:
    rgb = nes_rgb()
    w, h = TILE * len(ACTORS), TILE
    rows = [bytearray(w * 4) for _ in range(h)]
    for n, (chr_file, pal_sym, mirrored, _, _) in enumerate(ACTORS):
        pal = palette(pal_sym)   # colours 1-3; colour 0 is transparent
        for y, line in enumerate(actor_pixels(DEMO / chr_file, mirrored)):
            for x, c in enumerate(line):
                if not c:
                    continue
                argb = rgb[pal[c - 1]]
                o = (n * TILE + x) * 4
                rows[y][o:o + 4] = bytes(((argb >> 16) & 255, (argb >> 8) & 255, argb & 255, 255))

    out = SCRIPT_DIR / "tilesheets"
    write_png(out / "actors.png", [bytes(r) for r in rows], w, h)

    tiles = []
    for n, (_, _, _, cls, props) in enumerate(ACTORS):
        p = "".join(f'   <property name="{k}" type="int" value="{v}"/>\n' for k, v in props.items())
        tiles.append(f' <tile id="{n}" type="{cls}">\n  <properties>\n{p}  </properties>\n </tile>\n')
    (out / "actors.tsx").write_text(
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        f'<tileset version="1.10" tiledversion="1.10.2" name="actors" tilewidth="{TILE}" tileheight="{TILE}" '
        f'tilecount="{len(ACTORS)}" columns="{len(ACTORS)}" objectalignment="bottom">\n'
        f' <image source="actors.png" width="{w}" height="{h}"/>\n'
        + "".join(tiles) + '</tileset>\n')
    print(f"wrote {out / 'actors.png'} and actors.tsx ({len(ACTORS)} actors)")


if __name__ == "__main__":
    main()
