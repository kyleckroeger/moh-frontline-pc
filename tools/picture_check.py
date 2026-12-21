#!/usr/bin/env python3
"""Pictures against the original (stage 8 of the verification): the frame the player sees after chosen game
updates, from the original in Dolphin and from the port in the same game state, compared with a tolerance.

  tools/picture_check.py dolphin --decomp DECOMP --work WORK [--routes R,...]
      Builds each route's parity image with the decomp's probes and PT_PICTURES set to the route's capture
      points (POINTS below; add_probes.py --define), runs it in Dolphin (dolphin_boot.py run, one at a time)
      and writes WORK/pic_ROUTE.log. The parity trace prints each picture from the frame buffer in main
      memory, as the YUYV words the GameCube's video interface scans out.

  tools/picture_check.py port --exe EXE --disc DISC --runs RUNS --work WORK [--routes ...] [--template DIR]
      Plays each route on the port (headless, lockstep, 640x448), with the Dolphin run's disc reads and slow
      frames as its schedule (--dvd-schedule: the capture itself takes Dolphin half a second, which shifts what
      follows), and dumps the same frames (--picture-updates). Checks that its trace matches the Dolphin
      run's, so both pictures show the same game state.

  tools/picture_check.py compare --runs RUNS --work WORK --sheets DIR [--routes ...] [--tol 24]
      Decodes Dolphin's pictures and compares each with the port's: the port's frame goes through the copy
      the GameCube makes to the frame buffer (the vertical deflicker filter of GXNtsc480IntDf, 1/4 1/2 1/4,
      then RGB to YCbCr 4:2:2), and luma and chroma are compared per pixel. Prints per picture the share of
      pixels whose luma differs by more than --tol, the mean difference and the worst 32-pixel tile, and
      writes DIR/ROUTE_B_U.png: Dolphin's, the port's and the difference (amplified, red where over --tol).

The pictures are named by the program's start (B: 0 at boot, 1 after the first level end...) and the update.
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import parity_check  # noqa: E402
import trace_compare  # noqa: E402
from level_smoke import CRASH, windows_path, kill_leftovers  # noqa: E402

# Per route: the updates after which to take the picture. Every route boots through the intro movies (to update
# 1827), the title and menus; a level's loading screen starts at 2681 and play at about 2750. The level routes then
# walk, turn and fire (3300-3650), change weapons and throw (4150-4600), look up and down, aim (L at 5124) and
# advance (5350-7050).
LEVEL = [2700, 2770, 3000, 3560, 4250, 5136, 6000, 7400]
POINTS = {
    "route_menu": [300, 1000, 1500, 1900, 2200, 2500, 2900, 3300, 3700, 4100, 4500, 4900, 5300, 5700, 6100, 6500,
                   7000],
    "m1_opening": [2700, 2770, 2900, 3100, 3400, 3800, 4100, 4500, 5000, 6000, 7400, 8800],
    "route_1_2": [600, 1900, 2690, 2800, 3500, 3620, 4500, 5136, 6000, 7000],
    "route_quit_1_2": [2770, 7020, 9100, 9900, 10700, 11500, 12350, 13000, 15400, 18000, 20400, 23000],
    "route_2_1": LEVEL,
    "route_2_3": LEVEL,
    "route_3_2": LEVEL,
    "route_4_1": LEVEL,
    "route_4_3": LEVEL,
    "route_5_2": LEVEL,
    "route_5_4": LEVEL,
    "route_6_2": sorted(LEVEL + [3300, 3400, 3800, 5500, 6700, 6760]),  # 5500, 6700: the beams over the trench
    "route_7_1": LEVEL,
}

PIC = re.compile(r"PIC (\d+) (begin (\d+)x(\d+)|end hash=([0-9a-f]+))")
PIX = re.compile(r"PIX (\d+) (\d+) (=?[0-9a-f]+)")


# --- pictures -------------------------------------------------------------------------------------------

def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(None, 4)
    w, h = int(parts[1]), int(parts[2])
    return w, h, data[len(data) - w * h * 3:]


def write_png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def dolphin_pictures(log):
    """{(boot, update): (w, h, yuyv bytes)} from a Dolphin log's PIC and PIX lines."""
    out, boot, cur = {}, -1, None
    with open(log, errors="replace") as f:
        for line in f:
            at = line.find("PT ")
            if at >= 0 and line[at:].split()[2:3] == ["B"]:
                boot += 1
                continue
            at = line.find("PIX ")
            if at >= 0 and cur is not None:
                m = PIX.match(line, at)
                if m:
                    off, data = int(m.group(2)), m.group(3)
                    words = cur[2]
                    if data[0] == "=":
                        word = bytes.fromhex(data[1:])
                        n = min(64, len(words) // 4 - off)
                        words[off * 4:(off + n) * 4] = word * n
                    else:
                        b = bytes.fromhex(data)
                        words[off * 4:off * 4 + len(b)] = b
                continue
            at = line.find("PIC ")
            if at >= 0:
                m = PIC.match(line, at)
                if not m:
                    continue
                if m.group(3):
                    w, h = int(m.group(3)), int(m.group(4))
                    cur = (w, h, bytearray(w * h * 2), int(m.group(1)))
                elif cur is not None:
                    out[(max(boot, 0), cur[3])] = (cur[0], cur[1], bytes(cur[2]))
                    cur = None
    return out


def clamp(v):
    return 0 if v < 0 else 255 if v > 255 else int(v + 0.5)


def yuyv_to_rgb(w, h, yuyv):
    """BT.601 studio range, as the video interface's YCbCr 4:2:2 (Y0 Cb Y1 Cr per pair)."""
    rgb = bytearray(w * h * 3)
    for i in range(0, w * h, 2):
        y0, u, y1, v = yuyv[2 * i:2 * i + 4]
        cu, cv = u - 128, v - 128
        r, g, b = 1.596 * cv, -0.392 * cu - 0.813 * cv, 2.017 * cu
        for k, y in ((0, y0), (1, y1)):
            yy = 1.164 * (y - 16)
            j = 3 * (i + k)
            rgb[j], rgb[j + 1], rgb[j + 2] = clamp(yy + r), clamp(yy + g), clamp(yy + b)
    return bytes(rgb)


def deflicker(w, h, rgb):
    """GXSetCopyFilter's vertical filter with GXNtsc480IntDf's taps (8+8, 10+12+10, 8+8 of 64)."""
    out = bytearray(len(rgb))
    stride = 3 * w
    for y in range(h):
        a = rgb[max(y - 1, 0) * stride:(max(y - 1, 0) + 1) * stride]
        b = rgb[y * stride:(y + 1) * stride]
        c = rgb[min(y + 1, h - 1) * stride:(min(y + 1, h - 1) + 1) * stride]
        out[y * stride:(y + 1) * stride] = bytes((p + 2 * q + r + 2) >> 2 for p, q, r in zip(a, b, c))
    return bytes(out)


def rgb_to_yuyv(w, h, rgb):
    out = bytearray(w * h * 2)
    for i in range(0, w * h, 2):
        j = 3 * i
        r0, g0, b0, r1, g1, b1 = rgb[j:j + 6]
        y0 = 0.257 * r0 + 0.504 * g0 + 0.098 * b0 + 16
        y1 = 0.257 * r1 + 0.504 * g1 + 0.098 * b1 + 16
        r, g, b = (r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2
        u = -0.148 * r - 0.291 * g + 0.439 * b + 128
        v = 0.439 * r - 0.368 * g - 0.071 * b + 128
        out[2 * i:2 * i + 4] = bytes((clamp(y0), clamp(u), clamp(y1), clamp(v)))
    return bytes(out)


def compare_yuyv(w, h, a, b, tol, tile=32):
    """Luma per pixel, chroma per pair: share of pixels over tol, mean luma difference, worst tile, the luma
    difference per pixel and the chroma difference per pair."""
    n = w * h
    dy = bytearray(n)
    dc = bytearray(n // 2)
    over = total = ctotal = 0
    tiles = {}
    for p in range(0, n, 2):
        o = 2 * p
        d0, d1 = abs(a[o] - b[o]), abs(a[o + 2] - b[o + 2])
        c = max(abs(a[o + 1] - b[o + 1]), abs(a[o + 3] - b[o + 3]))
        dy[p], dy[p + 1], dc[p // 2] = d0, d1, c
        total += d0 + d1
        ctotal += c
        for k, d in ((0, d0), (1, d1)):
            if d > tol or c > tol:
                over += 1
                key = (((p + k) % w) // tile, ((p + k) // w) // tile)
                tiles[key] = tiles.get(key, 0) + 1
    worst = max(tiles.items(), key=lambda kv: kv[1]) if tiles else ((0, 0), 0)
    return dict(over=over / n, mean=total / n, cmean=2 * ctotal / n,
                tile=(worst[0][0] * tile, worst[0][1] * tile), tile_over=worst[1] / (tile * tile), dy=dy, dc=dc)


def sheet(path, w, h, dolphin_rgb, port_rgb, r, tol):
    """Dolphin | port | difference side by side."""
    diff = bytearray(w * h * 3)
    for i in range(w * h):
        d = max(r["dy"][i], r["dc"][i // 2])
        v = min(255, d * 6)
        if d > tol:
            diff[3 * i:3 * i + 3] = bytes((255, v // 3, v // 3))
        else:
            diff[3 * i:3 * i + 3] = bytes((v, v, v))
    gap = 8
    W = 3 * w + 2 * gap
    rows = []
    sep = b"\x40" * (3 * gap)
    for y in range(h):
        s = slice(3 * w * y, 3 * w * (y + 1))
        rows.append(dolphin_rgb[s] + sep + port_rgb[s] + sep + bytes(diff[s]))
    write_png(path, W, h, b"".join(rows))


# --- runs -----------------------------------------------------------------------------------------------

def cmd_dolphin(args):
    for route in args.routes:
        script, level = parity_check.ROUTES[route]
        points = POINTS[route]
        build = os.path.join(args.decomp, "build", "pic")
        os.makedirs(build, exist_ok=True)
        cpp = os.path.join(build, route + ".cpp")
        elf = os.path.join(build, route + "_pic.elf")
        subprocess.run([sys.executable, "research/tools/input_script.py", script, cpp], cwd=args.decomp, check=True)
        probes = [cpp, "research/probes/clock_probe.cpp", "research/probes/arena_probe.cpp"]
        if level:
            probes.append("research/probes/levels/level_%s.cpp" % level)
        probes.append("research/probes/parity_trace.cpp")
        subprocess.run([sys.executable, "research/tools/add_probes.py"] + probes
                       + ["--define", "PT_PICTURES=" + ",".join(map(str, points)), "--output", elf],
                       cwd=args.decomp, check=True, stdout=subprocess.DEVNULL)
        start = time.monotonic()
        out = subprocess.run([sys.executable, "research/tools/dolphin_boot.py", "run", "--work", args.work, elf,
                              "--secs", str(args.secs), "--until", str(max(points) + 2), "--tag", "pic_" + route],
                             cwd=args.decomp, capture_output=True, text=True)
        got = dolphin_pictures(os.path.join(args.work, "pic_%s.log" % route))
        print("%-16s %d of %d pictures, %.0f s %s" % (route, len(got), len(points), time.monotonic() - start,
                                                     out.stdout.strip().splitlines()[-1][:120] if out.stdout else ""))


def run_port(args, route):
    run = os.path.join(args.runs, route)
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(run)
    if args.template:
        shutil.copytree(args.template, os.path.join(run, "user"))
    else:
        os.makedirs(os.path.join(run, "user"))
    script, level = parity_check.ROUTES[route]
    shutil.copy(os.path.join(parity_check.DECOMP, script), os.path.join(run, "route.txt"))
    log = os.path.join(args.work, "pic_%s.log" % route)
    lines = parity_check.pt_lines(log)
    with open(os.path.join(run, "schedule.txt"), "w", newline="\n") as f:
        f.write(parity_check.dvd_schedule(lines))
    with open(os.path.join(run, "dolphin_trace.txt"), "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    points = POINTS[route]
    boots = max(1, sum(1 for l in lines if l.split()[2:3] == ["B"]))  # a quit or a level end starts it again
    w = windows_path(run)
    cmd = [args.exe, "--headless", "--lockstep", "--resolution", "original", "--prompts", "gamecube",
           # the original's look, not the player's defaults: compared with Dolphin's pictures
           "--msaa", "1", "--aniso", "1", "--aspect", "original", "--no-smooth-motion",
           "--user", w + "\\user",
           "--exit-after", str(boots * (max(points) + 2500)), "--input-script", w + "\\route.txt", "--trace", w + "\\trace.txt",
           "--dvd-schedule", w + "\\schedule.txt", "--dump-frames", w + "\\pics",
           "--picture-updates", ",".join(map(str, points))]
    if level:
        cmd += ["--route-level", level]
    cmd.append(args.disc)
    start = time.monotonic()
    with open(os.path.join(run, "out.txt"), "w") as out:
        proc = subprocess.Popen(cmd, cwd=run, stdout=out, stderr=subprocess.STDOUT)
        try:
            proc.wait(args.timeout)
        except subprocess.TimeoutExpired:
            kill_leftovers(w)
            proc.wait(30)
    text = open(os.path.join(run, "out.txt"), errors="replace").read()
    crash = next((l.strip() for l in text.splitlines() if CRASH.match(l.strip())), None)
    # The same game state: the port's trace against the Dolphin run's, to the last picture.
    end = max(points)
    ra, sa = parity_check.parse_lines(parity_check.trim(lines, end))
    rb, sb = parity_check.parse_lines(parity_check.trim(parity_check.pt_lines(os.path.join(run, "trace.txt")), end))
    report, _ = trace_compare.compare_records(ra, rb, sa, sb, {}, 0.0, 3, "dolphin", "port")
    first = report.get("first_divergence")
    pics = len([n for n in os.listdir(os.path.join(run, "pics"))]) if os.path.isdir(os.path.join(run, "pics")) else 0
    return "%-16s %d of %d pictures, %.0f s, trace %s%s" % (
        route, pics, len(points), time.monotonic() - start,
        "matches" if not first else "differs at %s" % first, ", " + crash if crash else "")


def cmd_port(args):
    import concurrent.futures
    args.exe = os.path.abspath(args.exe)
    os.makedirs(args.runs, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for line in pool.map(lambda r: run_port(args, r), args.routes):
            print(line, flush=True)


def cmd_compare(args):
    os.makedirs(args.sheets, exist_ok=True)
    rows = ["route,boot,update,over_tol,mean_luma,mean_chroma,worst_tile,worst_tile_over"]
    for route in args.routes:
        log = os.path.join(args.work, "pic_%s.log" % route)
        if not os.path.exists(log):
            print("%s: no Dolphin run" % route)
            continue
        got = dolphin_pictures(log)
        for (boot, update), (w, h, yuyv) in sorted(got.items()):
            ppm = os.path.join(args.runs, route, "pics", "pic_%d_%06d.ppm" % (boot, update))
            if not os.path.exists(ppm):
                print("%-16s %d %6d: no port picture" % (route, boot, update))
                continue
            pw, ph, prgb = read_ppm(ppm)
            if (pw, ph) != (w, h):
                print("%-16s %d %6d: sizes differ (%dx%d, %dx%d)" % (route, boot, update, w, h, pw, ph))
                continue
            port_yuyv = rgb_to_yuyv(w, h, deflicker(w, h, prgb))
            r = compare_yuyv(w, h, yuyv, port_yuyv, args.tol)
            drgb = yuyv_to_rgb(w, h, yuyv)
            name = "%s_%d_%06d" % (route, boot, update)
            sheet(os.path.join(args.sheets, name + ".png"), w, h, drgb, yuyv_to_rgb(w, h, port_yuyv), r, args.tol)
            line = "%s,%d,%d,%.4f,%.2f,%.2f,%d:%d,%.3f" % (route, boot, update, r["over"], r["mean"], r["cmean"],
                                                          r["tile"][0], r["tile"][1], r["tile_over"])
            rows.append(line)
            print(line, flush=True)
    with open(os.path.join(args.sheets, "results.csv"), "w") as f:
        f.write("\n".join(rows) + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("action", choices=["dolphin", "port", "compare", "points"])
    ap.add_argument("--routes", default=",".join(POINTS))
    ap.add_argument("--decomp", help="dolphin: the decomp checkout with the picture probes (parity-trace)")
    ap.add_argument("--work", help="Dolphin's work folder (dolphin_boot.py prepare), WSL path")
    ap.add_argument("--secs", type=int, default=900)
    ap.add_argument("--exe")
    ap.add_argument("--disc")
    ap.add_argument("--runs")
    ap.add_argument("--template")
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--timeout", type=float, default=900)
    ap.add_argument("--sheets")
    ap.add_argument("--tol", type=int, default=24)
    args = ap.parse_args()
    args.routes = [r for r in args.routes.split(",") if r]
    for r in args.routes:
        if r not in POINTS:
            ap.error("no capture points for %s" % r)
    if args.action == "points":
        for r in args.routes:
            print("%-16s %s" % (r, ",".join(map(str, POINTS[r]))))
    elif args.action == "dolphin":
        cmd_dolphin(args)
    elif args.action == "port":
        cmd_port(args)
    else:
        cmd_compare(args)


if __name__ == "__main__":
    main()
