#!/usr/bin/env python3
"""Compare two folders of frame dumps (--dump-frames), frame by frame, with a tolerance.

    python3 tools/frame_compare.py A_DIR B_DIR [--tol 8] [--diff OUT_DIR] [--csv FILE]

For runs that should draw the same pictures: the same lockstep run on two graphics backends (--backend d3d12 and
vulkan), on WARP (--warp), or with a setting on and off. Pairs the .ppm files both folders have by name, and per
frame prints the share of pixels whose largest channel difference is above --tol, the mean difference, the
largest, and the 64-pixel tile that differs most. Rounding and filtering differ a little between GPUs and
backends; a real difference shows as many pixels over the tolerance, or a large one in a tile. --diff writes
an amplified difference picture (.ppm) of every frame that has pixels over the tolerance.
"""

import argparse
import glob
import os
import sys


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(None, 4)  # P6 WIDTH HEIGHT 255, then the pixels
    width, height = int(parts[1]), int(parts[2])
    return width, height, data[len(data) - width * height * 3:]


def compare(a, b, tol, tile=64):
    wa, ha, pa = a
    wb, hb, pb = b
    if (wa, ha) != (wb, hb):
        return None
    n = wa * ha
    over = 0
    total = 0
    largest = 0
    tiles = {}
    diff = bytearray(n * 3)
    for i in range(n):
        j = 3 * i
        d = max(abs(pa[j] - pb[j]), abs(pa[j + 1] - pb[j + 1]), abs(pa[j + 2] - pb[j + 2]))
        total += d
        if d > largest:
            largest = d
        if d > tol:
            over += 1
            key = ((i % wa) // tile, (i // wa) // tile)
            tiles[key] = tiles.get(key, 0) + 1
        v = min(255, d * 8)
        diff[j] = diff[j + 1] = diff[j + 2] = v
    worst = max(tiles.items(), key=lambda kv: kv[1]) if tiles else ((0, 0), 0)
    return {"over": over / n, "mean": total / n, "max": largest,
            "tile": "%d,%d" % (worst[0][0] * tile, worst[0][1] * tile), "tile_over": worst[1] / (tile * tile),
            "diff": (wa, ha, bytes(diff))}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--tol", type=int, default=8, help="largest channel difference that counts as the same")
    ap.add_argument("--diff", help="write difference pictures here")
    ap.add_argument("--csv", help="write the results here")
    args = ap.parse_args()

    names = sorted(set(os.path.basename(p) for p in glob.glob(os.path.join(args.a, "*.ppm")))
                   & set(os.path.basename(p) for p in glob.glob(os.path.join(args.b, "*.ppm"))))
    if not names:
        sys.exit("no .ppm files in both folders")
    if args.diff:
        os.makedirs(args.diff, exist_ok=True)
    lines = ["frame,over_tol,mean,max,worst_tile,worst_tile_over"]
    worst_over = 0.0
    for name in names:
        r = compare(read_ppm(os.path.join(args.a, name)), read_ppm(os.path.join(args.b, name)), args.tol)
        if r is None:
            print("%s: sizes differ" % name)
            continue
        line = "%s,%.5f,%.3f,%d,%s,%.3f" % (name, r["over"], r["mean"], r["max"], r["tile"], r["tile_over"])
        lines.append(line)
        print(line)
        worst_over = max(worst_over, r["over"])
        if args.diff and r["over"] > 0:
            w, h, px = r["diff"]
            with open(os.path.join(args.diff, name), "wb") as f:
                f.write(b"P6 %d %d 255\n" % (w, h) + px)
    if args.csv:
        with open(args.csv, "w") as f:
            f.write("\n".join(lines) + "\n")
    print("%d frames; worst share of pixels over %d: %.5f" % (len(names), args.tol, worst_over))


if __name__ == "__main__":
    main()
