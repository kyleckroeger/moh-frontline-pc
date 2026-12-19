#!/usr/bin/env python3
"""Smoke-test campaign levels: start each with --level, play a simple script in lockstep, and report.

    python3 tools/level_smoke.py --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' \\
        --runs /mnt/c/.../level-runs [--template /mnt/c/.../user-template] [--levels 1,2,6_1...] \\
        [--frames 4000] [--jobs 4] [--dump-every 500] [--extra '--end-level 600']

Run from WSL: the .exe runs through Windows interop, headless (no window, no sound) and with --lockstep, so a
run is reproducible and as fast as the PC allows. The run folder (--runs) must be on a Windows drive. Each level
gets RUNS/<level>/ with a fresh user folder (a copy of --template, or empty), the output (out.txt), the frame log
(frames.csv), frame dumps (dump/*.ppm, also as .png) and result.json; RUNS/summary.md and summary.json collect
them.

Per level it records whether the level started (the first game update in it), the frame and time that took,
how many frames ran, a crash (with the backtrace, symbolised when llvm-symbolizer is found: $LLVM_MINGW or
build/tools/llvm-mingw; source lines need moh_frontline.debug next to the .exe), a lockstep stall (the game stopped waiting: it hangs), warning and error lines, CPU
time per frame in play (median and 99th percentile, all threads), frames per second, peak memory, and, per
dumped frame, how much of it is black or magenta.

The input script: after the level starts, A every 100 frames for a while (intro and objective screens), then
the main stick forward, a turn left every 150 frames, a strafe every 400, and fire (Mouse1) every 45.
"""

import argparse
import concurrent.futures
import csv
import json
import os
import re
import shutil
import statistics
import struct
import subprocess
import sys
import threading
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The campaign in play order (start_level.cpp).
CAMPAIGN = ["6_1", "6_2", "1_1", "1_2", "1_3", "1_4", "2_1", "2_2", "2_3", "3_1",
            "3_2", "3_3", "4_1", "4_2", "4_3", "5_1", "5_2", "5_3", "5_4"]

CRASH = re.compile(r"^(Access violation at address|Exception 0x|Aborted)")
STALL = "lockstep: the game hasn't waited"


def level_id(text):
    """'3' or '1_1' -> '1_1'."""
    if text.isdigit() and 1 <= int(text) <= len(CAMPAIGN):
        return CAMPAIGN[int(text) - 1]
    if text in CAMPAIGN:
        return text
    raise argparse.ArgumentTypeError("not a level: %s" % text)


def windows_path(path):
    return subprocess.run(["wslpath", "-w", path], capture_output=True, text=True, check=True).stdout.strip()


def press_script(frames, start=150):
    """The scripted input, from `start`: presented frames; a press lasts 6, FROM-TO holds."""
    p = []
    for f in range(start, min(frames, start + 1200), 100):
        p.append((f, "%d:a" % f))
    walk = start + 300
    p.append((walk, "%d-%d:forward" % (walk, frames)))
    for f in range(walk + 100, frames, 150):
        p.append((f, "%d:lookleft" % f))
    for f in range(walk + 200, frames, 400):
        p.append((f, "%d-%d:strafeleft" % (f, min(f + 59, frames))))
    for f in range(walk + 50, frames, 45):
        p.append((f, "%d:key=Mouse1" % f))
    return ",".join(text for _, text in sorted(p))


def find_tool(name):
    for folder in (os.environ.get("LLVM_MINGW"), os.path.join(ROOT, "build", "tools", "llvm-mingw")):
        if folder and os.path.exists(os.path.join(folder, "bin", name)):
            return os.path.join(folder, "bin", name)
    return shutil.which(name)


def symbolise(exe, offsets):
    """Names for backtrace offsets, from the debug info in moh_frontline.debug next to the .exe."""
    tool = find_tool("llvm-symbolizer")
    if tool is None or not offsets:
        return []
    if not os.path.exists(os.path.splitext(exe)[0] + ".debug"):
        print("(no %s.debug next to the .exe: backtraces get function names but no source lines)"
              % os.path.splitext(os.path.basename(exe))[0], file=sys.stderr)
    out = subprocess.run([tool, "--relative-address", "--obj=" + exe, "--functions=short", "--no-inlines"]
                         + offsets, capture_output=True, text=True).stdout
    names, lines = [], out.split("\n")
    i = 0
    while i < len(lines):
        if lines[i].strip():
            names.append("%s (%s)" % (lines[i].strip(), os.path.basename(lines[i + 1].strip()) if i + 1 < len(lines) else ""))
            i += 2
        else:
            i += 1
    return names


def write_png(ppm, png):
    """A .ppm frame dump as .png, and how much of it is black, magenta and its mean brightness."""
    with open(ppm, "rb") as f:
        data = f.read()
    parts = data.split(None, 4)  # P6 WIDTH HEIGHT 255, then the pixels
    width, height = int(parts[1]), int(parts[2])
    pixels = data[len(data) - width * height * 3:]
    raw = b"".join(b"\0" + pixels[y * width * 3:(y + 1) * width * 3] for y in range(height))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)

    with open(png, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
    n = width * height
    step = 7  # sample every 7th pixel: enough for fractions
    black = magenta = total = 0
    luma = 0
    for i in range(0, n, step):
        r, g, b = pixels[3 * i], pixels[3 * i + 1], pixels[3 * i + 2]
        total += 1
        luma += (r * 3 + g * 6 + b) / 10
        if r < 8 and g < 8 and b < 8:
            black += 1
        if r > 200 and g < 60 and b > 200:
            magenta += 1
    return {"black": round(black / total, 3), "magenta": round(magenta / total, 4), "luma": round(luma / total, 1)}


def kill_leftovers(run_dir_win):
    """Ends this run's game processes (found by the run folder in their command line), nothing else."""
    needle = run_dir_win.replace("'", "''")
    script = ("Get-CimInstance Win32_Process -Filter \"Name='moh_frontline.exe'\" | "
              "Where-Object { $_.CommandLine -like '*%s*' } | "
              "ForEach-Object { Stop-Process -Id $_.ProcessId -Force; $_.ProcessId }" % needle)
    out = subprocess.run(["powershell.exe", "-NoProfile", "-Command", script], capture_output=True, text=True)
    return [l.strip() for l in out.stdout.split("\n") if l.strip()]


def percentile(values, p):
    if not values:
        return None
    s = sorted(values)
    return s[min(len(s) - 1, int(round(p / 100 * (len(s) - 1))))]


def run_level(args, level, presses):
    run = os.path.join(args.runs, level)
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(os.path.join(run, "dump"))
    if args.template:
        shutil.copytree(args.template, os.path.join(run, "user"))
    else:
        os.makedirs(os.path.join(run, "user"))
    run_win = windows_path(run)
    cmd = [args.exe, "--headless", "--lockstep", "--user", run_win + "\\user", "--level", level,
           "--exit-after", str(args.frames), "--frame-log", run_win + "\\frames.csv",
           "--dump-frames", run_win + "\\dump", "--dump-every", str(args.dump_every), "--press", presses]
    cmd += args.extra.split() if args.extra else []
    cmd.append(args.disc)
    start = time.monotonic()
    result = {"level": level, "index": CAMPAIGN.index(level) + 1}
    stalled_at = None
    lines = []
    with open(os.path.join(run, "out.txt"), "w") as out:
        proc = subprocess.Popen(cmd, cwd=run, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                errors="replace", bufsize=1)
        def pump():
            for line in proc.stdout:
                out.write(line)
                lines.append(line.rstrip("\n"))
        reader = threading.Thread(target=pump, daemon=True)
        reader.start()
        while proc.poll() is None:
            time.sleep(0.5)
            elapsed = time.monotonic() - start
            if stalled_at is None and any(STALL in l for l in lines[-50:]):
                stalled_at = elapsed
            if (stalled_at is not None and elapsed - stalled_at > 10) or elapsed > args.timeout:
                result["killed"] = kill_leftovers(run_win)
                result["timed_out"] = stalled_at is None
                proc.wait(30)
                break
        reader.join(5)
    result["exit_code"] = proc.returncode
    result["wall_s"] = round(time.monotonic() - start, 2)

    # Output.
    crash = None
    for i, l in enumerate(lines):
        if CRASH.match(l.strip()):
            trace = next((x for x in lines[i + 1:i + 4] if x.startswith("backtrace:")), "")
            offsets = [t for t in trace.split()[1:] if t.startswith("0x")]
            crash = {"what": l.strip(), "backtrace": trace, "symbols": symbolise(args.exe_wsl, offsets[:16])}
            break
    result["crash"] = crash
    stall = None
    for i, l in enumerate(lines):
        if l.startswith("lockstep:"):
            traces = [x for x in lines[i + 1:i + 40] if x.startswith("backtrace:")]
            offsets = [t for t in (traces[0].split()[1:] if traces else []) if t.startswith("0x")]
            stall = {"what": l, "symbols": symbolise(args.exe_wsl, offsets[:16])}
            break
    result["stall"] = stall
    counts = {}
    for l in lines:
        s = l.strip()
        if not s or s.startswith("backtrace:") or s.startswith("  thread ") or s.startswith("--"):
            continue
        if re.search(r"warning|error|fatal|incompatible|failed|can't|assert", s, re.I):
            key = re.sub(r"idx: \d+", "idx: N", s)
            counts[key] = counts.get(key, 0) + 1
    result["messages"] = counts

    # Frame log.
    rows = []
    try:
        with open(os.path.join(run, "frames.csv")) as f:
            for r in csv.DictReader(f):
                rows.append({k: float(v) for k, v in r.items()})
    except (OSError, ValueError):
        pass
    result["frames"] = int(rows[-1]["frame"]) if rows else 0
    first = next((r for r in rows if r["level_updates"] > 0), None)
    result["loaded"] = first is not None
    result["first_play_frame"] = int(first["frame"]) if first else None
    result["time_to_play_ms"] = round(first["wall_ms"]) if first else None
    play = [r for r in rows if first and r["frame"] > first["frame"] + 30]
    cpu = [b["cpu_ms"] - a["cpu_ms"] for a, b in zip(play, play[1:])]
    wall = [b["wall_ms"] - a["wall_ms"] for a, b in zip(play, play[1:])]
    result["play_frames"] = len(play)
    result["cpu_ms_median"] = round(statistics.median(cpu), 2) if cpu else None
    result["cpu_ms_p99"] = round(percentile(cpu, 99), 2) if cpu else None
    result["fps"] = round(1000 * len(wall) / sum(wall), 1) if wall and sum(wall) > 0 else None
    result["peak_working_set_mb"] = max((r["working_set_mb"] for r in rows), default=None)
    result["peak_private_mb"] = max((r["private_mb"] for r in rows), default=None)
    result["level_updates"] = int(rows[-1]["level_updates"]) if rows else 0

    # Frame dumps.
    images = {}
    for name in sorted(os.listdir(os.path.join(run, "dump"))):
        if name.endswith(".ppm"):
            png = os.path.join(run, "dump", name[:-4] + ".png")
            try:
                images[name[:-4]] = write_png(os.path.join(run, "dump", name), png)
            except (OSError, ValueError, IndexError) as e:
                images[name[:-4]] = {"error": str(e)}
    result["images"] = images
    with open(os.path.join(run, "result.json"), "w") as f:
        json.dump(result, f, indent=1)
    return result


def summary(results):
    out = ["| # | Level | Loads | Frames | First play frame | Time to play | Crash / hang | CPU ms/frame (median, p99) "
           "| fps | Peak MB (ws/private) | Warnings |", "|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in results:
        problem = "crash: " + r["crash"]["what"] if r["crash"] else ("hang: " + r["stall"]["what"] if r["stall"] else
                                                                    ("timeout" if r.get("timed_out") else "-"))
        warn = "; ".join("%s x%d" % (k[:70], v) for k, v in sorted(r["messages"].items(), key=lambda kv: -kv[1])
                         if "aurora::card" not in k) or "-"
        out.append("| %d | %s | %s | %d | %s | %s | %s | %s, %s | %s | %s/%s | %s |" % (
            r["index"], r["level"], "yes" if r["loaded"] else "no", r["frames"], r["first_play_frame"],
            "%d ms" % r["time_to_play_ms"] if r["time_to_play_ms"] is not None else "-", problem,
            r["cpu_ms_median"], r["cpu_ms_p99"], r["fps"], r["peak_working_set_mb"], r["peak_private_mb"], warn))
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", required=True, help="moh_frontline.exe, a WSL path on a Windows drive")
    ap.add_argument("--disc", required=True, help="the disc image, as a Windows path")
    ap.add_argument("--runs", required=True, help="folder for the runs, on a Windows drive (WSL path)")
    ap.add_argument("--template", help="user folder to copy into each run (WSL path)")
    ap.add_argument("--levels", default=",".join(CAMPAIGN), help="levels: 1-19 or MISSION_STAGE, comma-separated")
    ap.add_argument("--frames", type=int, default=4000)
    ap.add_argument("--dump-every", type=int, default=500)
    ap.add_argument("--jobs", type=int, default=4, help="games at once (at most 4)")
    ap.add_argument("--timeout", type=float, default=900, help="seconds before a run is ended")
    ap.add_argument("--no-input", action="store_true", help="no scripted input (the game idles)")
    ap.add_argument("--extra", default="", help="more options for the game")
    args = ap.parse_args()
    args.exe_wsl = os.path.abspath(args.exe)
    args.runs = os.path.abspath(args.runs)
    levels = [level_id(t.strip()) for t in args.levels.split(",") if t.strip()]
    presses = "" if args.no_input else press_script(args.frames)
    if args.no_input:
        presses = "%d:lookleft" % (args.frames + 100)  # scripted, so the real keyboard and mouse stay out
    os.makedirs(args.runs, exist_ok=True)
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(args.jobs, 4))) as pool:
        futures = {pool.submit(run_level, args, level, presses): level for level in levels}
        for fut in concurrent.futures.as_completed(futures):
            r = fut.result()
            results.append(r)
            print("%s: %s, %d frames, %s" % (r["level"], "started" if r["loaded"] else "did not start", r["frames"],
                                             "crash" if r["crash"] else "hang" if r["stall"] else "ok"), flush=True)
    results.sort(key=lambda r: r["index"])
    with open(os.path.join(args.runs, "summary.json"), "w") as f:
        json.dump(results, f, indent=1)
    with open(os.path.join(args.runs, "summary.md"), "w") as f:
        f.write(summary(results))
    print(summary(results))


if __name__ == "__main__":
    main()
