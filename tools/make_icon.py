#!/usr/bin/env python3
"""Draws the executable's icon, pc/main/moh_frontline.ico: a sand-coloured star on an olive rounded square.

    python3 tools/make_icon.py [OUT]

A placeholder, deliberately plain and drawn from nothing but geometry: no artwork from the game or its publisher.
Replace the .ico with your own if you like; moh_frontline.rc only needs the file name. The output is the same
bytes every run, so a test can check the committed file is this script's.
"""

import math
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "pc", "main", "moh_frontline.ico")
SIZES = (16, 24, 32, 48, 64, 128, 256)
BACKGROUND = (59, 74, 47)   # olive drab
STAR = (216, 201, 163)      # sand
SAMPLES = 4                 # per pixel and axis, for smooth edges


def star_points(cx, cy, outer, inner):
    points = []
    for i in range(10):
        r = outer if i % 2 == 0 else inner
        a = -math.pi / 2 + i * math.pi / 5
        points.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return points


def inside_polygon(x, y, points):
    inside = False
    j = len(points) - 1
    for i in range(len(points)):
        xi, yi = points[i]
        xj, yj = points[j]
        if (yi > y) != (yj > y) and x < (xj - xi) * (y - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def inside_rounded_square(x, y, size, radius):
    cx = min(max(x, radius), size - radius)
    cy = min(max(y, radius), size - radius)
    return (x - cx) ** 2 + (y - cy) ** 2 <= radius * radius


def render(size):
    """RGBA rows, size x size."""
    margin = size / 32
    square = size - 2 * margin
    star = star_points(size / 2, size / 2 + size * 0.03, size * 0.40, size * 0.40 * 0.382)
    rows = []
    for py in range(size):
        row = bytearray()
        for px in range(size):
            bg = fg = 0
            for sy in range(SAMPLES):
                for sx in range(SAMPLES):
                    x = px + (sx + 0.5) / SAMPLES
                    y = py + (sy + 0.5) / SAMPLES
                    if inside_rounded_square(x - margin, y - margin, square, square * 0.18):
                        bg += 1
                        if inside_polygon(x, y, star):
                            fg += 1
            n = SAMPLES * SAMPLES
            if bg == 0:
                row += bytes(4)
                continue
            t = fg / bg
            color = [round(BACKGROUND[c] + (STAR[c] - BACKGROUND[c]) * t) for c in range(3)]
            row += bytes(color + [round(255 * bg / n)])
        rows.append(bytes(row))
    return rows


def png(size, rows):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    raw = b"".join(b"\0" + r for r in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def ico(images):
    """An .ico of PNG images (Windows Vista and later read PNG at every size)."""
    header = struct.pack("<HHH", 0, 1, len(images))
    offset = len(header) + 16 * len(images)
    entries, data = b"", b""
    for size, image in images:
        dim = 0 if size >= 256 else size
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(image), offset + len(data))
        data += image
    return header + entries + data


def build():
    return ico([(s, png(s, render(s))) for s in SIZES])


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else OUT
    with open(out, "wb") as f:
        f.write(build())
    print(out)


if __name__ == "__main__":
    main()
