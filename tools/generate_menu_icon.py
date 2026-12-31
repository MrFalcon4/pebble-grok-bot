#!/usr/bin/env python3
"""Generate the 25x25 Grok Bot launcher menu icon.

Pixel-aligned black line art on a transparent background:
rounded chat bubble with a tail and two solid 3x3 eyes.
Bubble outline is one continuous 2 px stroke. No anti-aliasing.
"""

from __future__ import annotations

import argparse
import struct
import zlib
from pathlib import Path

SIZE = 25
BLACK = (0, 0, 0, 255)
CLEAR = (0, 0, 0, 0)

# '#' = opaque black (0,0,0,255); '.' = fully transparent.
# 25 rows of 25 columns. Bubble outline is one continuous 2 px stroke:
# the tail's left edge continues the bubble's left side, and its diagonal
# joins the bottom edge. Eyes are solid 3x3 blocks.
PIXELS = [
    ".........................",
    ".........................",
    ".........................",
    ".....###############.....",
    "....#################....",
    "...###.............###...",
    "..##.................##..",
    "..##.................##..",
    "..##....###...###....##..",
    "..##....###...###....##..",
    "..##....###...###....##..",
    "..##.................##..",
    "..##.................##..",
    "..##.................##..",
    "...###.............###...",
    "....##....###########....",
    "....##...###########.....",
    "....##..##...............",
    "....##.##................",
    "....####.................",
    "....###..................",
    "....##...................",
    ".........................",
    ".........................",
    ".........................",
]


def _validate(rows: list[str]) -> None:
    if len(rows) != SIZE:
        raise SystemExit(f"expected {SIZE} rows, got {len(rows)}")
    for y, row in enumerate(rows):
        if len(row) != SIZE:
            raise SystemExit(f"row {y} has length {len(row)}, expected {SIZE}")
        if any(ch not in ".#" for ch in row):
            raise SystemExit(f"row {y} has characters other than '.' and '#'")


def _png_chunk(tag: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(tag + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)


def write_png(path: Path, rows: list[str]) -> None:
    raw = bytearray()
    for row in rows:
        raw.append(0)  # filter: None
        for ch in row:
            raw.extend(BLACK if ch == "#" else CLEAR)
    ihdr = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)
    png = b"".join(
        [
            b"\x89PNG\r\n\x1a\n",
            _png_chunk(b"IHDR", ihdr),
            _png_chunk(b"IDAT", zlib.compress(bytes(raw), 9)),
            _png_chunk(b"IEND", b""),
        ]
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "resources" / "images" / "menu_icon.png",
        help="output PNG path",
    )
    args = parser.parse_args()
    _validate(PIXELS)
    write_png(args.output, PIXELS)
    black = sum(ch == "#" for row in PIXELS for ch in row)
    print(f"wrote {args.output} ({SIZE}x{SIZE} RGBA, {black} black pixels)")


if __name__ == "__main__":
    main()
