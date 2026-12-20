#!/usr/bin/env python3
"""Benchmark: play fixed stretches of the heaviest levels in real time and report CPU and GPU time per frame.

    python3 tools/bench.py run --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' --runs /mnt/c/.../bench
        [--template /mnt/c/.../user-folder] [--levels 3_3,6_1,5_4,2_3] [--configs default,smooth,...]
        [--repeats 3] [--cores N] [--exe-b /mnt/c/.../other.exe]
    python3 tools/bench.py report --runs /mnt/c/.../bench
    python3 tools/bench.py load --exe ... --disc ... --runs /mnt/c/.../load [--levels all] [--repeats 2] [--exe-b ...]

Each run is a windowed game in real time (not --lockstep: the game paces itself as when played) with --fps max and
--no-vsync, started at a level with --level and played with that level's golden script (golden.py), plus the stick
held left and right in turns so that the view turns continuously and frames are redrawn between updates as when a
player turns. The window doesn't take focus. --perf-log records, per game update, the CPU time of the game's main
thread and of Aurora's FIFO processor (the game's GX commands into draws), and per presented frame the render
worker's CPU time and the frame's GPU time (timestamp queries). Only updates and frames from --from (a game frame,
past loading and the briefing) to the end count.

CPU time is each thread's own (QueryThreadCycleTime): time it waited, or was kept off its core by other programs,
doesn't count, so the numbers hold up on a busy PC better than wall-clock times do. Frame rates and 1% lows are
wall-clock and do suffer from a busy PC. Configurations run interleaved (A B A B ...) so that a change in the PC's
load hits all of them alike; the spread between repeats is reported as the noise.

Configurations (--configs, comma-separated; extra options are added to each run):
    default       the defaults: aspect original, no smoothing (--no-smooth-motion), msaa 1, aniso 1, the window's
                  height (1080)
    smooth        --smooth-motion (on foot the camera predicted)
    smooth-holdcam  --smooth-motion --hold-camera-on-foot (on foot the camera held, as before the prediction)
    fill          --aspect fill (16:9 with the wide pass)
    fill-nowide   --aspect fill --wide-pass off
    fill-smooth   --aspect fill --smooth-motion
    quality       --msaa 4 --aniso 16
    native        --resolution original (640x448 drawn, scaled to the window)
--cores N limits each run to N cores (--cpu-cores), as a slower PC would. --exe-b runs every configuration with a
second build too (name: CONFIG@b), for before and after.

`report` reads the run folder again (summary.md, summary.json).

`load` times starting each level as a player would, windowed with the default settings: from the process's start to
the first update of play, in phases: until Aurora has started (with the pipelines compiled: S in the perf log), the
game's start-up until its first frame, the frames before the loading screen (on a first start, the memory card check's
60 frames), the loading screen itself, and the disc reads and main thread CPU time in it. Each level's user folder is
started once to fill its caches (pipelines, Dawn's shader cache), as after a player's first start, then timed
--repeats times. --exe-b (or --b-extra, such as --loading-waits) times a second build or setting alike (name @b).
"""

import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import golden  # noqa: E402
from level_smoke import windows_path, kill_leftovers  # noqa: E402

CONFIGS = {
    "default": ["--no-smooth-motion"],
    "smooth": ["--smooth-motion"],
    "smooth-holdcam": ["--smooth-motion", "--hold-camera-on-foot"],
    "smooth-hold": ["--smooth-motion", "--hold-vertices"],  # particles, tracers and faces not blended
    "fill": ["--aspect", "fill", "--wide-pass", "on"],
    "fill-nowide": ["--aspect", "fill", "--wide-pass", "off"],
    "fill-smooth": ["--aspect", "fill", "--wide-pass", "on", "--smooth-motion"],
    "quality": ["--msaa", "4", "--aniso", "16"],
    "native": ["--resolution", "original"],
}
# Settings every run states, so a template's settings.ini doesn't change them.
BASE = ["--fps", "max", "--no-vsync", "--window-size", "1920x1080", "--resolution", "1080", "--aspect", "original",
        "--wide-pass", "on", "--msaa", "1", "--aniso", "1", "--hud", "edges"]
# Where each level's measured stretch is: golden-script play starts at frame 450. 6_1 is the landing craft.
LEVELS = ["3_3", "6_1", "5_4", "2_3"]
FROM = 900
TO = 2700
TURN_HOLD = 90  # frames the stick is held left, then right, back to back: the view always turns


def bench_script(level, frames):
    """The level's golden script, with the stick turning the view left and right throughout play."""
    items = [golden.golden_script(level, frames)]
    f = golden.START + 320
    side = "lookleft"
    while f < frames:
        items.append("%d-%d:%s" % (f, min(f + TURN_HOLD, frames), side))
        side = "lookright" if side == "lookleft" else "lookleft"
        f += TURN_HOLD + 1
    return ",".join(items)


def percentile(values, p):
    if not values:
        return None
    v = sorted(values)
    k = (len(v) - 1) * p / 100.0
    lo = int(k)
    hi = min(lo + 1, len(v) - 1)
    return v[lo] + (v[hi] - v[lo]) * (k - lo)


def stats(values):
    if not values:
        return None
    return {"n": len(values), "median": percentile(values, 50), "p95": percentile(values, 95),
            "p99": percentile(values, 99), "max": max(values), "mean": sum(values) / len(values)}


def parse_perf(path, start_frame):
    """Per-update and per-frame times (ms) from a --perf-log file, from game frame start_frame on."""
    updates, presents, gpu, drawn = [], [], {}, []
    tsc = None
    with open(path) as f:
        for line in f:
            p = line.rstrip("\n").split(",")
            if p[0] == "U":
                updates.append((int(p[1]), int(p[2]), int(p[3]), int(p[4]), int(p[5]), int(p[6]), float(p[7])))
            elif p[0] == "P":
                presents.append((int(p[1]), int(p[2]), p[3] == "1", int(p[4])))
            elif p[0] == "G":
                if int(p[1]) == 0:
                    drawn.append((int(p[2]), int(p[4]) / 1e6))
                else:
                    gpu[int(p[1])] = int(p[4]) / 1e6
            elif p[0] == "T":
                tsc = float(p[1])
    if tsc is None or not updates:
        return None
    ms = lambda cycles: cycles / tsc / 1000.0  # noqa: E731
    out = {"game": [], "main": [], "fifo": [], "wide": [], "worker_new": [], "worker_redraw": [], "gpu_new": [],
           "gpu_redraw": [], "gpu_draw": [], "intervals": []}
    # U: (frame, t_us, level_updates, main, fifo, process, wide_us)
    first = last = None
    for a, b in zip(updates, updates[1:]):
        if b[0] < start_frame or b[2] == 0:
            continue
        out["main"].append(ms(b[3] - a[3]))
        out["fifo"].append(ms(b[4] - a[4]))
        out["game"].append(ms(b[3] - a[3] + b[4] - a[4]))
        out["wide"].append(b[6] / 1000.0)
        first = first or a
        last = b
    if first is None:
        return None
    first_t, last_t = first[1], last[1]
    seconds = (last_t - first_t) / 1e6
    out["cores"] = ms(last[5] - first[5]) / 1000.0 / seconds if seconds > 0 else None  # the whole process's CPU
    inside = [p for p in presents if first_t <= p[1] <= last_t]
    for a, b in zip(presents, presents[1:]):
        if not (first_t <= b[1] <= last_t):
            continue
        out["worker_redraw" if b[2] else "worker_new"].append(ms(b[3] - a[3]))
        out["intervals"].append((b[1] - a[1]) / 1000.0)
        if b[0] in gpu:
            out["gpu_redraw" if b[2] else "gpu_new"].append(gpu[b[0]])
    # New frames drawn apart from their present (deferred: --smooth-motion): their draw's GPU time.
    out["gpu_draw"] = [g for t, g in drawn if first_t <= t <= last_t]
    out["seconds"] = seconds
    out["fps"] = len(inside) / seconds if seconds > 0 else 0
    out["updates_per_s"] = len(out["game"]) / seconds if seconds > 0 else 0
    out["redraws_per_s"] = sum(1 for p in inside if p[2]) / seconds if seconds > 0 else 0
    worst = sorted(out["intervals"], reverse=True)[:max(1, len(out["intervals"]) // 100)]
    out["low1"] = 1000.0 / (sum(worst) / len(worst)) if worst else None
    return out


def summarise(parsed):
    s = {k: stats(v) for k, v in parsed.items() if isinstance(v, list) and k != "intervals"}
    for k in ("fps", "redraws_per_s", "updates_per_s", "low1", "cores", "seconds"):
        s[k] = parsed[k]
    s["gpu_all"] = stats(parsed["gpu_new"] + parsed["gpu_redraw"] + parsed["gpu_draw"])
    # At 140 frames a second, 60 of them new: GPU and render worker time per second, from the medians and from the
    # 95th percentiles.
    med = lambda k, q="median": s[k][q] if s.get(k) else 0.0  # noqa: E731
    redraw_gpu = med("gpu_redraw") or med("gpu_new")
    s["gpu140"] = 60 * (med("gpu_new") + med("gpu_draw")) + 80 * redraw_gpu
    s["gpu140_p95"] = 60 * (med("gpu_new", "p95") + med("gpu_draw", "p95")) + 80 * (med("gpu_redraw", "p95") or
                                                                                    med("gpu_new", "p95"))
    s["worker140"] = 60 * med("worker_new") + 80 * (med("worker_redraw") or med("worker_new"))
    return s


def run_one(args, exe, level, config, repeat, frames, start):
    name = "%s-%s-r%d" % (level, config.replace("@", "_"), repeat)
    run = os.path.join(args.runs, name)
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(run)
    if args.template:
        shutil.copytree(args.template, os.path.join(run, "user"))
    else:
        os.makedirs(os.path.join(run, "user"))
    run_win = windows_path(run)
    base_config = config.split("@")[0]
    cmd = [exe, "--user", run_win + "\\user", "--level", level, "--exit-after", str(frames), "--perf-log",
           run_win + "\\perf.csv", "--frame-log", run_win + "\\frames.csv", "--press", bench_script(level, frames)]
    cmd += BASE + CONFIGS[base_config]
    if args.cores:
        cmd += ["--cpu-cores", str(args.cores)]
    cmd += args.extra.split() if args.extra else []
    cmd.append(args.disc)
    t0 = time.monotonic()
    with open(os.path.join(run, "out.txt"), "w") as out:
        try:
            code = subprocess.run(cmd, cwd=run, stdout=out, stderr=subprocess.STDOUT, timeout=args.timeout).returncode
        except subprocess.TimeoutExpired:
            kill_leftovers(run_win)
            code = "timeout"
    result = {"level": level, "config": config, "repeat": repeat, "exit_code": code,
              "wall_s": round(time.monotonic() - t0, 1), "run": name}
    with open(os.path.join(run, "result.json"), "w") as f:
        json.dump(result, f)
    return result


def parse_load(path):
    """Phases of a start, in ms, from a --perf-log file."""
    S = None
    first = load = load_end = play = None
    reads = {}
    with open(path) as f:
        for line in f:
            p = line.rstrip("\n").split(",")
            if p[0] == "S":
                S = float(p[1])
            elif p[0] == "U":
                frame, t = int(p[1]), int(p[2]) / 1000.0
                hurried = len(p) > 8 and p[8] == "1"
                dvd = (int(p[9]), int(p[10]), int(p[11]) / 1000.0) if len(p) > 11 else (0, 0, 0.0)
                cpu = int(p[4])
                if first is None:
                    first = (frame, t, dvd, cpu)
                if play is None and int(p[3]) > 0:
                    play = (frame, t, dvd, cpu)
                reads[frame] = (t, dvd, cpu, hurried)
    if S is None or first is None or play is None:
        return None
    # The loading screen: from LoadTheGame's first frame, found as the first hurried frame or, with
    # --loading-waits, the long frame of its first big read (the frame before which no read has happened for a while).
    frames = sorted(reads)
    hurried = [f for f in frames if reads[f][3]]
    if hurried:
        load = hurried[0] - 1
    else:
        # Without hurried frames: the last frame before play that is followed by 30 or more frames without a read.
        load = None
        for i, f in enumerate(frames):
            if f >= play[0]:
                break
            later = [g for g in frames[i + 1:i + 31]]
            if len(later) == 30 and all(reads[g][1][0] == reads[f][1][0] for g in later):
                load = later[-1]
        load = load or first[0]
    lt = reads.get(load, reads[frames[0]])
    return {
        "aurora_ms": S,
        "startup_ms": first[1],
        "before_load_ms": lt[0] - first[1],
        "loading_ms": play[1] - lt[0],
        "loading_frames": play[0] - load,
        "loading_reads": play[2][0] - lt[1][0],
        "loading_mb": (play[2][1] - lt[1][1]) / 1e6,
        "loading_disc_ms": play[2][2] - lt[1][2],
        "to_play_ms": S + play[1],
    }


def run_load(args):
    levels = golden.CAMPAIGN if args.levels == "all" else [t.strip() for t in args.levels.split(",") if t.strip()]
    variants = [("", args.exe, [])]
    if args.exe_b or args.b_extra:
        variants.append(("@b", args.exe_b or args.exe, args.b_extra.split() if args.b_extra else []))
    results = {}
    for level in levels:
        for tag, exe, extra in variants:
            name = "%s%s" % (level, tag.replace("@", "_"))
            run = os.path.join(args.runs, name)
            shutil.rmtree(run, ignore_errors=True)
            os.makedirs(run)
            if args.template:
                shutil.copytree(args.template, os.path.join(run, "user"))
            else:
                os.makedirs(os.path.join(run, "user"))
            run_win = windows_path(run)
            for repeat in range(args.repeats + 1):  # the first fills the caches
                cmd = [exe, "--user", run_win + "\\user", "--level", level, "--exit-after", "220", "--perf-log",
                       run_win + "\\perf%d.csv" % repeat, "--press", "%d:lookleft" % 10000,
                       "--window-size", "1280x960"] + extra + [args.disc]
                with open(os.path.join(run, "out%d.txt" % repeat), "w") as out:
                    try:
                        subprocess.run(cmd, cwd=run, stdout=out, stderr=subprocess.STDOUT, timeout=args.timeout)
                    except subprocess.TimeoutExpired:
                        kill_leftovers(run_win)
                if repeat == 0:
                    continue
                phases = parse_load(os.path.join(run, "perf%d.csv" % repeat))
                if phases:
                    results.setdefault(level + tag, []).append(phases)
            r = results.get(level + tag)
            if r:
                print("%s%s: to play %.0f ms (loading screen %.0f ms)" % (
                    level, tag, statistics.median(x["to_play_ms"] for x in r),
                    statistics.median(x["loading_ms"] for x in r)), flush=True)
    with open(os.path.join(args.runs, "load.json"), "w") as f:
        json.dump(results, f, indent=1)
    load_report(args.runs)


def load_report(runs_dir):
    with open(os.path.join(runs_dir, "load.json")) as f:
        results = json.load(f)
    keys = ["aurora_ms", "startup_ms", "before_load_ms", "loading_ms", "loading_frames", "loading_reads",
            "loading_mb", "loading_disc_ms", "to_play_ms"]
    lines = ["# Loading", "", "Medians of the timed starts, ms (frames, reads, MB as counted).", "",
             "| level | n | " + " | ".join(keys) + " |", "|" + "---|" * (len(keys) + 2)]
    for name in sorted(results):
        r = results[name]
        lines.append("| %s | %d | %s |" % (name, len(r), " | ".join(
            fmt(statistics.median(x[k] for x in r), 0 if not k.endswith("mb") else 1) for k in keys)))
    text = "\n".join(lines) + "\n"
    with open(os.path.join(runs_dir, "load.md"), "w") as f:
        f.write(text)
    print(text)


def fmt(v, digits=2):
    return "-" if v is None else ("%.*f" % (digits, v))


def collect(runs_dir):
    """{(level, config): [summary per repeat]} from the run folders."""
    groups = {}
    for name in sorted(os.listdir(runs_dir)):
        rj = os.path.join(runs_dir, name, "result.json")
        pf = os.path.join(runs_dir, name, "perf.csv")
        if not (os.path.exists(rj) and os.path.exists(pf)):
            continue
        with open(rj) as f:
            r = json.load(f)
        parsed = parse_perf(pf, r.get("from", FROM))
        if parsed is None:
            continue
        groups.setdefault((r["level"], r["config"]), []).append(summarise(parsed))
    return groups


def pooled(reps, key, stat):
    vals = [r[key][stat] for r in reps if r.get(key)]
    return (statistics.median(vals), (max(vals) - min(vals)) if len(vals) > 1 else 0.0) if vals else (None, None)


def scalar(reps, key):
    vals = [r[key] for r in reps if r.get(key) is not None]
    return (statistics.median(vals), (max(vals) - min(vals)) if len(vals) > 1 else 0.0) if vals else (None, None)


def report(runs_dir):
    groups = collect(runs_dir)
    lines = ["# Benchmark", "",
             "Medians of the repeats; ± is the spread (max - min) between repeats. CPU and GPU in ms. game = the "
             "game's main thread + Aurora's FIFO processor per game update; wide = the wide pass's wall time per "
             "update; worker = render worker CPU per presented frame (new frame / redraw); GPU per presented frame "
             "(new / redraw); cores = the whole process's CPU time per second.", "",
             "| level | config | n | game med | game p95 | game p99 | game max | main p99 | fifo p99 | wide med | "
             "worker new med/p99 | worker redraw med/p99 | GPU new med/p99 | GPU redraw med/p99 | fps | redraws/s | "
             "1% low fps | cores | GPU ms/s at 140 (med/p95) | worker ms/s at 140 |",
             "|" + "---|" * 20]
    table = {}
    for (level, config), reps in sorted(groups.items()):
        def pm(key, stat, d=2):
            m, spread = pooled(reps, key, stat)
            return "-" if m is None else ("%s ±%s" % (fmt(m, d), fmt(spread, d)))

        def pair(key, d=2):
            m1, _ = pooled(reps, key, "median")
            m2, _ = pooled(reps, key, "p99")
            return "%s / %s" % (fmt(m1, d), fmt(m2, d))

        def sc(key, d=0):
            m, spread = scalar(reps, key)
            return "-" if m is None else ("%s ±%s" % (fmt(m, d), fmt(spread, d)))
        lines.append("| %s | %s | %d | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s | %s / %s "
                     "| %s |" % (
            level, config, len(reps), pm("game", "median"), pm("game", "p95"), pm("game", "p99"), pm("game", "max"),
            pm("main", "p99"), pm("fifo", "p99"), pm("wide", "median"), pair("worker_new"), pair("worker_redraw"),
            pair("gpu_new", 3), pair("gpu_redraw", 3), sc("fps"), sc("redraws_per_s"), sc("low1"),
            sc("cores", 2), sc("gpu140"), sc("gpu140_p95"), sc("worker140")))
        table["%s/%s" % (level, config)] = reps
    text = "\n".join(lines) + "\n"
    with open(os.path.join(runs_dir, "summary.md"), "w") as f:
        f.write(text)
    with open(os.path.join(runs_dir, "summary.json"), "w") as f:
        json.dump(table, f, indent=1)
    print(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["run", "report", "load", "load-report"])
    ap.add_argument("--exe", help="moh_frontline.exe, a WSL path on a Windows drive")
    ap.add_argument("--exe-b", help="a second build, run with every configuration too (CONFIG@b)")
    ap.add_argument("--disc", help="the disc image, as a Windows path")
    ap.add_argument("--runs", required=True, help="folder for the runs, on a Windows drive (WSL path)")
    ap.add_argument("--template", help="user folder to copy into each run (WSL path)")
    ap.add_argument("--levels", default=",".join(LEVELS))
    ap.add_argument("--configs", default="default,smooth,fill,fill-nowide,quality,native")
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--from", dest="start", type=int, default=FROM, help="first game frame measured")
    ap.add_argument("--to", type=int, default=TO, help="the last game frame (the run ends there)")
    ap.add_argument("--cores", type=int, default=0, help="limit each run to N cores")
    ap.add_argument("--extra", help="more options for every run, space-separated")
    ap.add_argument("--timeout", type=int, default=300)
    ap.add_argument("--b-extra", help="load: options for the second variant (with or without --exe-b)")
    args = ap.parse_args()
    args.runs = os.path.abspath(args.runs)
    if args.command == "report":
        report(args.runs)
        return
    if args.command == "load-report":
        load_report(args.runs)
        return
    if not args.exe or not args.disc:
        ap.error("run needs --exe and --disc")
    os.makedirs(args.runs, exist_ok=True)
    if args.command == "load":
        if args.levels == ",".join(LEVELS):
            args.levels = "all"
        run_load(args)
        return
    configs = [c.strip() for c in args.configs.split(",") if c.strip()]
    for c in configs:
        if c not in CONFIGS:
            ap.error("unknown configuration %s (%s)" % (c, ", ".join(CONFIGS)))
    exes = [("", args.exe)] + ([("@b", args.exe_b)] if args.exe_b else [])
    levels = [golden.level_id(t.strip()) if hasattr(golden, "level_id") else t.strip()
              for t in args.levels.split(",") if t.strip()]
    for repeat in range(args.repeats):
        for level in levels:
            order = [(c + tag, exe) for c in configs for tag, exe in exes]
            if repeat % 2:
                order.reverse()  # A B, then B A: drifts in the PC's load hit both alike
            for config, exe in order:
                r = run_one(args, exe, level, config, repeat, args.to, args.start)
                r["from"] = args.start
                with open(os.path.join(args.runs, r["run"], "result.json"), "w") as f:
                    json.dump(r, f)
                print("%s %s r%d: exit %s, %.0f s" % (level, config, repeat, r["exit_code"], r["wall_s"]),
                      flush=True)
    report(args.runs)


if __name__ == "__main__":
    main()
