#!/usr/bin/env python3
"""Draw a level's map from the route bot's log, seen from above, as a PNG: for planning routes.

    python3 tools/level_plot.py LOG OUT.png [--box X0,Y0,X1,Y1] [--z Z0,Z1] [--scale PX_PER_M] [--mark PATTERN...]
        [--route]

LOG is a bot log (route.txt.log) with the level's `node` and `object` lines (the bot writes them as the level
starts). Drawn: path nodes (grey, brighter higher up; disabled ones dark red) and their links, trigger volumes with
messages (orange outlines, labelled with their index), soldiers (blue), power-ups (green), objects whose class or
object name contains a --mark pattern (yellow, labelled), and with --route the player's positions in the log
(white). +x is right, +y up; the grid's lines are 10 m apart, labelled at the left and bottom edges.
Output is derived from game data: don't commit it.
"""
import argparse
import re
import struct
import sys
import zlib

# A 3x5 font: digits, minus, comma, letters as needed.
FONT = {
    "0": "111101101101111", "1": "010110010010111", "2": "111001111100111", "3": "111001111001111",
    "4": "101101111001001", "5": "111100111001111", "6": "111100111101111", "7": "111001001001001",
    "8": "111101111101111", "9": "111101111001111", "-": "000000111000000", ",": "000000000010100",
    ".": "000000000000010", " ": "000000000000000",
}


class Canvas:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = bytearray(w * h * 3)

    def set(self, x, y, c):
        if 0 <= x < self.w and 0 <= y < self.h:
            i = (y * self.w + x) * 3
            self.px[i:i + 3] = bytes(c)

    def line(self, x0, y0, x1, y1, c):
        n = int(max(abs(x1 - x0), abs(y1 - y0))) + 1
        for k in range(n + 1):
            t = k / n
            self.set(int(round(x0 + (x1 - x0) * t)), int(round(y0 + (y1 - y0) * t)), c)

    def rect(self, x0, y0, x1, y1, c, fill=False):
        if fill:
            for y in range(int(min(y0, y1)), int(max(y0, y1)) + 1):
                for x in range(int(min(x0, x1)), int(max(x0, x1)) + 1):
                    self.set(x, y, c)
        else:
            self.line(x0, y0, x1, y0, c)
            self.line(x1, y0, x1, y1, c)
            self.line(x1, y1, x0, y1, c)
            self.line(x0, y1, x0, y0, c)

    def text(self, x, y, s, c):
        for ch in s:
            g = FONT.get(ch)
            if g:
                for r in range(5):
                    for col in range(3):
                        if g[r * 3 + col] == "1":
                            self.set(x + col, y + r, c)
            x += 4

    def save(self, path):
        rows = b"".join(b"\0" + bytes(self.px[y * self.w * 3:(y + 1) * self.w * 3]) for y in range(self.h))

        def chunk(t, b):
            return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
        with open(path, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", self.w, self.h, 8, 2, 0, 0, 0)) +
                    chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def parse(log):
    nodes, objects, route = {}, [], []
    for line in open(log, errors="replace"):
        w = line.split()
        if len(w) >= 5 and w[1] == "node":
            x, y, z = (float(v) for v in w[3].split(","))
            links = [int(v) for v in w[5].split(",")] if len(w) > 5 else []
            nodes[int(w[2])] = (x, y, z, w[4] == "1", links)
        elif len(w) >= 3 and w[1] == "object":
            o = dict(index=int(w[2]), line=line)
            for k in w[3:]:
                if "=" in k:
                    a, b = k.split("=", 1)
                    o[a] = b
            m = re.search(r" at (-?[\d.]+),(-?[\d.]+),(-?[\d.]+)", line)
            o["pos"] = tuple(float(v) for v in m.groups())
            o["size"] = tuple(float(v) for v in o.get("size", "1,1,1").split(","))
            objects.append(o)
        else:
            m = re.match(r"\d+ at (-?[\d.]+),(-?[\d.]+),(-?[\d.]+) yaw", line)
            if m:
                route.append(tuple(float(v) for v in m.groups()))
    return nodes, objects, route


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("out")
    ap.add_argument("--box", help="X0,Y0,X1,Y1 (default: everything)")
    ap.add_argument("--z", help="Z0,Z1: only what is between these heights")
    ap.add_argument("--scale", type=float, default=6.0, help="pixels a metre")
    ap.add_argument("--mark", nargs="*", default=[])
    ap.add_argument("--route", action="store_true")
    args = ap.parse_args()
    nodes, objects, route = parse(args.log)
    z0, z1 = (float(v) for v in args.z.split(",")) if args.z else (-1e9, 1e9)
    pts = [(n[0], n[1]) for n in nodes.values()] + [o["pos"][:2] for o in objects]
    if args.box:
        x0, y0, x1, y1 = (float(v) for v in args.box.split(","))
    else:
        x0, x1 = min(p[0] for p in pts) - 5, max(p[0] for p in pts) + 5
        y0, y1 = min(p[1] for p in pts) - 5, max(p[1] for p in pts) + 5
    s = args.scale
    w, h = int((x1 - x0) * s) + 1, int((y1 - y0) * s) + 1
    if w * h > 30e6:
        sys.exit("too big: %dx%d (use --box or a smaller --scale)" % (w, h))
    cv = Canvas(w, h)

    def P(x, y):
        return (x - x0) * s, (y1 - y) * s
    for gx in range(int(x0 // 10) * 10, int(x1) + 1, 10):
        X, _ = P(gx, 0)
        cv.line(X, 0, X, h - 1, (30, 30, 40))
        cv.text(int(X) + 2, h - 7, str(gx), (90, 90, 110))
    for gy in range(int(y0 // 10) * 10, int(y1) + 1, 10):
        _, Y = P(0, gy)
        cv.line(0, Y, w - 1, Y, (30, 30, 40))
        cv.text(2, int(Y) + 2, str(gy), (90, 90, 110))
    zs = [n[2] for n in nodes.values() if z0 <= n[2] <= z1] or [0]
    zmin, zmax = min(zs), max(zs)
    inz = {i for i, n in nodes.items() if z0 <= n[2] <= z1}
    for i in inz:
        x, y, z, en, links = nodes[i]
        for j in links:
            if j in inz and j > i:
                a, b = P(x, y), P(nodes[j][0], nodes[j][1])
                cv.line(a[0], a[1], b[0], b[1], (60, 60, 60))
    for i in inz:
        x, y, z, en, _ = nodes[i]
        t = (z - zmin) / (zmax - zmin) if zmax > zmin else 0.5
        c = (int(90 + 165 * t),) * 3 if en else (140, 30, 30)
        X, Y = P(x, y)
        cv.rect(X - 1, Y - 1, X + 1, Y + 1, c, fill=True)
    if args.route:
        for x, y, z in route:
            X, Y = P(x, y)
            cv.rect(X - 1, Y - 1, X + 1, Y + 1, (255, 255, 255), fill=True)
    for o in objects:
        x, y, z = o["pos"]
        if not z0 - 3 <= z <= z1 + 3:
            continue
        X, Y = P(x, y)
        name = (o.get("class", "") + " " + o.get("obj", "")).lower()
        if any(m.lower() in name for m in args.mark):
            cv.rect(X - 3, Y - 3, X + 3, Y + 3, (255, 230, 0), fill=True)
            cv.text(int(X) + 5, int(Y) - 2, str(o["index"]), (255, 230, 0))
        elif o.get("type") == "3":
            cv.rect(X - 2, Y - 2, X + 2, Y + 2, (60, 120, 255), fill=True)
        elif o.get("type") == "4":
            cv.rect(X - 2, Y - 2, X + 2, Y + 2, (40, 220, 60), fill=True)
        elif o.get("type") == "1" and ("enter" in o or "activate" in o):
            a, b = o["size"][0], o["size"][1] if o.get("shape") != "0" else o["size"][0]
            col = (255, 140, 0) if "activate" not in o else (255, 60, 200)
            cv.rect(X - a * s, Y - a * s, X + a * s, Y + a * s, col)
            cv.text(int(X) - 4, int(Y) - 2, str(o["index"]), col)
    cv.save(args.out)
    print("%s: %dx%d, x %.0f..%.0f, y %.0f..%.0f" % (args.out, w, h, x0, x1, y0, y1))


if __name__ == "__main__":
    main()
