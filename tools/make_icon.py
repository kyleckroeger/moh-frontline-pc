#!/usr/bin/env python3
"""Draws the executable's icon, pc/main/moh_frontline.ico: a worn silver star, bevelled like a medal, on a black
rounded square with a thin dull metal rim, in the black-and-white typewriter look of the port's prompts and settings.

    python3 tools/make_icon.py [OUT]

Drawn from nothing but geometry and a fixed noise for grit: no artwork from the game or its publisher.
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
BACKGROUND = (20, 19, 18)   # the keys' warm black
RIM = (128, 124, 114)       # dull nickel, as the keys' rims
SILVER = (196, 198, 202)    # the star's metal, before light
LIGHT = (-0.45, -0.6, 0.66)  # from the upper left, towards the viewer
SAMPLES = 4                 # per pixel and axis, for smooth edges


def noise(ix, iy, seed):
    """A fixed value in [0, 1) for integer coordinates: grit that is the same bytes every run."""
    h = (ix * 374761393 + iy * 668265263 + seed * 2147483647) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 0xFFFF) / 65536.0


def grit(x, y, size, seed):
    """Two octaves of blocky noise scaled to the icon, so small sizes stay clean."""
    cell = max(1.0, size / 48)
    a = noise(int(x / cell), int(y / cell), seed)
    b = noise(int(x / (cell * 3)), int(y / (cell * 3)), seed + 7)
    return 0.6 * a + 0.4 * b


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


def normalize(v):
    length = math.sqrt(sum(c * c for c in v))
    return tuple(c / length for c in v)


def star_facets(cx, cy, outer, inner):
    """The star as 10 bevelled facets: each is the centre (raised) and two neighbouring points of the outline."""
    points = star_points(cx, cy, outer, inner)
    height = outer * 0.55
    light = normalize(LIGHT)
    facets = []
    for i in range(10):
        a, b = points[i], points[(i + 1) % 10]
        # The plane through (cx, cy, height), a and b (both at height 0).
        u = (a[0] - cx, a[1] - cy, -height)
        v = (b[0] - cx, b[1] - cy, -height)
        n = normalize((u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]))
        if n[2] < 0:
            n = tuple(-c for c in n)
        diffuse = max(0.0, sum(n[k] * light[k] for k in range(3)))
        facets.append(([(cx, cy), a, b], 0.28 + 0.85 * diffuse))
    return points, facets


def render(size):
    """RGBA rows, size x size."""
    margin = size / 32
    square = size - 2 * margin
    radius = square * 0.18
    rim = max(1.0, size / 40)
    outline, facets = star_facets(size / 2, size / 2 + size * 0.03, size * 0.40, size * 0.40 * 0.40)
    edge = max(0.8, size / 64)  # the star's dark edge
    rows = []
    for py in range(size):
        row = bytearray()
        for px in range(size):
            acc = [0.0, 0.0, 0.0]
            covered = 0
            for sy in range(SAMPLES):
                for sx in range(SAMPLES):
                    x = px + (sx + 0.5) / SAMPLES
                    y = py + (sy + 0.5) / SAMPLES
                    if not inside_rounded_square(x - margin, y - margin, square, radius):
                        continue
                    covered += 1
                    if not inside_rounded_square(x - margin - rim, y - margin - rim, square - 2 * rim, radius - rim):
                        shade = 0.85 + 0.3 * (1 - y / size)
                        color = [c * shade for c in RIM]
                    else:
                        g = grit(x, y, size, 1)
                        color = [c * (0.75 + 0.5 * g) for c in BACKGROUND]
                    for tri, light in facets:
                        if inside_polygon(x, y, tri):
                            g = grit(x, y, size, 2)
                            wear = 0.82 + 0.3 * g
                            color = [min(255.0, c * light * wear) for c in SILVER]
                            # A dark line along the outline, as a struck medal's edge.
                            if not inside_polygon(x, y, star_points(size / 2, size / 2 + size * 0.03,
                                                                    size * 0.40 - edge, (size * 0.40 - edge) * 0.40)):
                                color = [c * 0.45 for c in color]
                            break
                    for k in range(3):
                        acc[k] += color[k]
            n = SAMPLES * SAMPLES
            if covered == 0:
                row += bytes(4)
                continue
            row += bytes([round(acc[k] / covered) for k in range(3)] + [round(255 * covered / n)])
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
