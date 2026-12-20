#!/usr/bin/env python3
"""The predicted camera's checks: from --camera-log files, how the camera's position moves on screen between updates.

    python3 tools/camera_check.py sim RUN_DIR... [--fps 144,240,500] [--json OUT]
    python3 tools/camera_check.py present FILE.present.csv... [--json OUT]
    python3 tools/camera_check.py run --exe ... --disc ... --runs DIR [--template DIR] [--levels 6_2,3_3,6_1]
        [--fps 144,240,max] [--configs predict,hold] [--frames 2700]
    python3 tools/camera_check.py frames --exe ... --disc ... --runs DIR [--template DIR] [--levels all]
        [--from 1000] [--count 600] [--jobs 2]

`sim` reads each run's camera.csv (a lockstep run with --smooth-motion --camera-log camera.csv, as from
`golden.py check --extra "--smooth-motion --camera-log camera.csv"`: one line per game update) and replays, at each
frame rate, what the render worker shows between updates (smooth_view.cpp's CameraPath): presents evenly spaced in
time, the path starting where the frame before's was headed and ending, on foot, where the next update's camera
will be (the game's camera follows the player an update late, so that is known as each frame is drawn). For comparison
it replays the camera held at each update (`hold`, --hold-camera-on-foot), blended one update late (`blend`,
--blend-camera) and extrapolated from the last move (`extrap`, --extrapolate-motion).

Per mode it reports, over the frames from the player's own view on foot:
- step: how far the camera moves on screen from one present to the next, median and largest, in the game's units
  (about a metre), against the largest move of one update;
- judder: per update of steady movement (the moves around it the same within 20%), n * sum(step^2) / sum(step)^2
  over its n presents: 1 when it moves evenly, n when it moves all at once (held);
- off path: how far the camera is shown from its real path (the straight lines between the positions of the update
  before, this one and the next): an overshoot past a stop or a corner;
- at events (stops, starts, turns of the move, jumps and landings, crouching, cuts): the largest step and the most
  off path in the update that starts with one and the one after.
And from the game's own line tests: frames predicted, cut short by a wall, and shown past one (the check: a line from
the real eye to where the last present before it showed the eye, crossing the level; must be 0).

`present` reads FILE.present.csv files from real-time runs (each presented frame's camera, from the render worker)
and reports the same step, judder and off-path figures as presented.

`run` plays each level in real time, one game at a time, in a window that doesn't take focus, with bench.py's script
(the level's golden script, with the stick turning the view left and right all the time), --smooth-motion, --latency
and --camera-log, at each --fps with --no-vsync, per configuration: `predict` (the default camera) and `hold`
(--hold-camera-on-foot, the camera held on foot as before). It then reports per run the presented camera's figures
(as `present`) and what --latency printed last: turning input's age, mouse motion's, the snap check, the camera
position's age, and frames a second, into summary.md.

`frames` checks the pictures of blended redraws on each level: in lockstep with the level's golden script and
--smooth-motion, every game frame from --from on (--count of them) is presented as it is and redrawn at alpha 0, 0.25,
0.5, 0.75 and 1 (--blend-test: 240 Hz's four redraws an update, and the update's own), each read back. It reports per
level: whether every alpha 1 redraw is byte-identical to the game's frame; alpha 0 against the frame before, as a
fraction of the game's own change from the frame before (how much of the motion blending explains); and for the
redraws between, how unlike both neighbouring game frames they are (the mean over colour bytes of the difference
from the nearer frame, and the largest excess of a 64-pixel tile's over the tile's own change between the two frames:
a stretched or torn triangle, or a smear, makes a tile more unlike both than they are unlike each other); and the blended matrices' own checks (translation on the segment between updates, rotation orthonormal).
"""

import argparse
import csv
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import time

UPDATE = 1001.0 / 60000.0  # seconds
MAX_STEP = 1.0  # smooth_view.cpp's kMaxCameraStep
PREDICT_ON, PREDICT_CLAMPED = 1, 2


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def add(a, b):
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def scale(a, k):
    return (a[0] * k, a[1] * k, a[2] * k)


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def norm(a):
    return math.sqrt(dot(a, a))


def read_updates(path):
    rows = []
    with open(path) as f:
        for r in csv.DictReader(f):
            rows.append({
                "frame": int(r["frame"]), "view": r["view"] == "1", "look": r["look"] == "1",
                "flags": int(r["flags"]), "cut": int(r["cut"]) & 0xff,
                "carried": int(r["cut"]) >> 8, "p": (float(r["x"]), float(r["y"]), float(r["z"])),
                "raw": (float(r["mx"]), float(r["my"]), float(r["mz"])),
                "pred": (float(r["px"]), float(r["py"]), float(r["pz"])),
                "check": float(r["check_hit"]), "probe": float(r["probe_hit"]), "camera": r["camera"],
            })
    return rows


def continuous(prev, cur):
    return (prev is not None and prev["view"] and cur["view"] and prev["camera"] == cur["camera"] and cur["cut"] == 0
            and norm(sub(cur["p"], prev["p"])) <= MAX_STEP)


class Path:
    """smooth_view.cpp's CameraPath for one game frame: from s at phase 0 to target at phase 1."""

    def __init__(self, s, target):
        self.s, self.target = s, target

    def at(self, phase):
        k = min(1.0, max(0.0, phase))
        return add(self.s, scale(sub(self.target, self.s), k))


def simulate(rows, fps, mode):
    """The camera position shown at each present: a list of (row index, phase, position)."""
    shown = []
    last = None
    per_update = 1.0 / (fps * UPDATE)  # presents per update
    k = 0.0
    for i, cur in enumerate(rows):
        if not cur["view"]:
            last = None
            continue
        prev = rows[i - 1] if i > 0 else None
        nxt = rows[i + 1] if i + 1 < len(rows) else None
        cont = continuous(prev, cur)
        p = cur["p"]
        # The phases of this update's presents: the first right as it arrives, then every 1/fps.
        phases = []
        t = k
        while t < 1.0:
            phases.append(t)
            t += per_update
        k = t - 1.0
        if mode == "hold":
            for ph in phases:
                shown.append((i, ph, p))
            last = p
            continue
        if mode == "blend":
            for ph in phases:
                pos = add(prev["p"], scale(sub(p, prev["p"]), ph)) if cont else p
                shown.append((i, ph, pos))
            continue
        if mode == "extrap":
            for ph in phases:
                pos = add(p, scale(sub(p, prev["p"]), ph)) if cont else p
                shown.append((i, ph, pos))
            continue
        # predict: from where the frame before's path was headed
        keep = cont and last is not None and norm(sub(last, p)) <= MAX_STEP
        if not keep:
            path = Path(p, p)
        else:
            path = Path(last, add(p, cur["pred"]) if cur["flags"] & PREDICT_ON else p)
        for ph in phases:
            shown.append((i, ph, path.at(ph)))
        last = path.target
    return shown


def events(rows):
    """Per row index, the kinds of event the update after it starts with."""
    out = {}
    for i in range(1, len(rows) - 1):
        a, b, c = rows[i - 1], rows[i], rows[i + 1]
        if not (continuous(a, b) and continuous(b, c)):
            if c["cut"] or (b["view"] and c["view"] and b["camera"] != c["camera"]):
                out.setdefault(i + 1, set()).add("cut")
            continue
        v0, v1 = sub(b["p"], a["p"]), sub(c["p"], b["p"])
        h0, h1 = (v0[0], v0[1], 0.0), (v1[0], v1[1], 0.0)
        kinds = set()
        if norm(h0) > 0.02 and norm(h1) < 0.005:
            kinds.add("stop")
        if norm(h0) < 0.005 and norm(h1) > 0.02:
            kinds.add("start")
        if norm(h0) > 0.02 and norm(h1) > 0.02 and dot(h0, h1) < math.cos(math.radians(30)) * norm(h0) * norm(h1):
            kinds.add("turn")
        if v0[2] - v1[2] > 0.02 and v1[2] > -0.005 and norm(h1) < 0.2:
            kinds.add("land")  # coming down, then not
        if v1[2] - v0[2] > 0.05:
            kinds.add("jump")
        if norm(h0) < 0.005 and norm(h1) < 0.005 and abs(v1[2]) > 0.003 and abs(v1[2] - v0[2]) > 0.003:
            kinds.add("crouch")
        if c["carried"] != b["carried"]:
            kinds.add("ride")
        if c["look"] != b["look"]:
            kinds.add("look")  # death, mounting, a scripted camera
        if kinds:
            out[i + 1] = kinds
    return out


def segment_distance(x, a, b):
    ab = sub(b, a)
    length = dot(ab, ab)
    k = 0.0 if length < 1e-12 else min(1.0, max(0.0, dot(sub(x, a), ab) / length))
    return norm(sub(x, add(a, scale(ab, k))))


def measure(rows, shown, foot_only=True):
    """Step, judder and off-path figures from the presents."""
    steps, judders, off = [], [], []
    by_row = {}
    for j in range(1, len(shown)):
        i0, _, a = shown[j - 1]
        i1, ph, b = shown[j]
        row = rows[i1]
        if i1 - i0 > 1 or (i1 != i0 and not continuous(rows[i0], row)):
            continue
        if foot_only and not (row["flags"] & PREDICT_ON or rows[i0]["flags"] & PREDICT_ON):
            continue
        step = norm(sub(b, a))
        prev = rows[i1 - 1] if i1 > 0 else None
        move = sub(row["p"], prev["p"]) if prev is not None and continuous(prev, row) else (0, 0, 0)
        steps.append(step)
        # Off the camera's real path: the segments between the update before, this one and the next.
        segs = []
        if prev is not None and continuous(prev, row):
            segs.append((prev["p"], row["p"]))
        nxt = rows[i1 + 1] if i1 + 1 < len(rows) else None
        if nxt is not None and continuous(row, nxt):
            segs.append((row["p"], nxt["p"]))
        d_off = min((segment_distance(b, x, y) for x, y in segs), default=norm(sub(b, row["p"])))
        off.append(d_off)
        d = by_row.setdefault(i1, {"steps": [], "off": 0.0, "move": norm(move)})
        d["steps"].append(step)
        d["off"] = max(d["off"], d_off)
    for i, d in by_row.items():
        total = sum(d["steps"])
        if total > 1e-3 and len(d["steps"]) > 1 and steady(rows, i):
            judders.append(len(d["steps"]) * sum(x * x for x in d["steps"]) / (total * total))
    return {"steps": steps, "judders": judders, "off": off, "by_row": by_row}


def steady(rows, i):
    """Whether the camera moves steadily around update i: the moves into i-1 through i+2 continuous, each longer than
    0.01 and within 20% of each other. Judder is measured there: elsewhere a window can hold only the end of a move."""
    if i < 2 or i + 2 >= len(rows):
        return False
    moves = []
    for k in range(i - 1, i + 3):
        if not continuous(rows[k - 1], rows[k]):
            return False
        moves.append(sub(rows[k]["p"], rows[k - 1]["p"]))
    lengths = [norm(m) for m in moves]
    return min(lengths) > 0.01 and max(lengths) < 1.2 * min(lengths) and all(
        dot(moves[0], m) > 0.95 * lengths[0] * norm(m) for m in moves)


def q(values, p):
    if not values:
        return 0.0
    s = sorted(values)
    return s[min(len(s) - 1, int(p * (len(s) - 1)))]


def sim(args):
    fpss = [float(x) for x in args.fps.split(",")]
    modes = ["hold", "blend", "extrap", "predict"]
    report = {}
    print("| run | fps | mode | steps | step median | step max | largest update move | judder mean | judder 99% | "
          "off path 99% | off path max |")
    print("|---|---|---|---|---|---|---|---|---|---|---|")
    for run in args.runs:
        path = run if run.endswith(".csv") else os.path.join(run, "camera.csv")
        rows = read_updates(path)
        name = os.path.basename(os.path.dirname(path)) if not run.endswith(".csv") else os.path.basename(path)
        ev = events(rows)
        moves = [norm(sub(rows[i]["p"], rows[i - 1]["p"])) for i in range(1, len(rows))
                 if continuous(rows[i - 1], rows[i]) and rows[i]["flags"] & PREDICT_ON]
        predicted = sum(1 for r in rows if r["flags"] & PREDICT_ON)
        clamped = sum(1 for r in rows if r["flags"] & PREDICT_CLAMPED)
        checked = sum(1 for r in rows if r["check"] > -2)
        crossed = [r["frame"] for r in rows if r["check"] >= 0]
        # The prediction against the next update's real position, and the last move's (extrapolating) for comparison.
        err_turn, err_raw = [], []
        for i in range(1, len(rows) - 1):
            r, n = rows[i], rows[i + 1]
            if r["flags"] & PREDICT_ON and not r["flags"] & PREDICT_CLAMPED and continuous(r, n):
                actual = sub(n["p"], r["p"])
                err_turn.append(norm(sub(r["pred"], actual)))
                err_raw.append(norm(sub(r["raw"], actual)))
        entry = {"predicted": predicted, "clamped": clamped, "checked": checked, "crossed": crossed,
                 "largest_move": max(moves) if moves else 0.0,
                 "pred_error": [statistics.mean(err_turn) if err_turn else 0, q(err_turn, 0.99),
                                max(err_turn) if err_turn else 0],
                 "extrap_error": [statistics.mean(err_raw) if err_raw else 0, q(err_raw, 0.99),
                                  max(err_raw) if err_raw else 0],
                 "events": {}, "modes": {}}
        for fps in fpss:
            for mode in modes:
                label = mode
                m = measure(rows, simulate(rows, fps, mode))
                key = "%g/%s" % (fps, label)
                entry["modes"][key] = {
                    "step_median": q(m["steps"], 0.5), "step_max": max(m["steps"]) if m["steps"] else 0.0,
                    "judder_mean": statistics.mean(m["judders"]) if m["judders"] else 0.0,
                    "judder_99": q(m["judders"], 0.99), "off_99": q(m["off"], 0.99),
                    "off_max": max(m["off"]) if m["off"] else 0.0}
                e = entry["modes"][key]
                print("| %s | %g | %s | %d | %.4f | %.4f | %.4f | %.2f | %.2f | %.4f | %.4f |"
                      % (name, fps, label, len(m["steps"]), e["step_median"], e["step_max"], entry["largest_move"],
                         e["judder_mean"], e["judder_99"], e["off_99"], e["off_max"]))
                # At events: the largest step and off-path distance in the update that starts with one (and the one after).
                per_kind = {}
                for i, kinds in ev.items():
                    for kind in kinds:
                        agg = per_kind.setdefault(kind, {"n": 0, "step_max": 0.0, "off_max": 0.0, "move_max": 0.0})
                        agg["n"] += 1
                        for j in (i, i + 1):
                            d = m["by_row"].get(j)
                            if d:
                                agg["step_max"] = max(agg["step_max"], max(d["steps"]))
                                agg["off_max"] = max(agg["off_max"], d["off"])
                                agg["move_max"] = max(agg["move_max"], d["move"])
                entry["events"][key] = per_kind
        report[name] = entry
        print("%s: %d frames predicted, %d cut short by a wall, %d checked, %d shown past a wall %s; error against "
              "the next update's position (mean, 99%%, max): predicted %.5f %.5f %.5f, the last move %.4f %.4f %.4f" % (
                  name, predicted, clamped, checked, len(crossed), crossed[:10], *entry["pred_error"],
                  *entry["extrap_error"]))
        for key in entry["events"]:
            if key.endswith("predict") or key.endswith("hold"):
                print("  %s events: %s" % (key, ", ".join(
                    "%s n=%d step %.4f off %.4f (update move %.4f)" % (k, v["n"], v["step_max"], v["off_max"],
                                                                        v["move_max"])
                    for k, v in sorted(entry["events"][key].items()))))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(report, f, indent=1)
    return 0


def present(args):
    report = {}
    print("| file | presents | step median | step max | judder mean | judder 99% | off path 99% | off path max | "
          "boundary step max |")
    print("|---|---|---|---|---|---|---|---|---|")
    for path in args.files:
        e = present_figures(path)
        report[path] = e
        print("| %s | %d | %.4f | %.4f | %.2f | %.2f | %.4f | %.4f | %.4f |" % (
            os.path.basename(os.path.dirname(path)) or path, e["presents"], e["step_median"], e["step_max"],
            e["judder_mean"], e["judder_99"], e["off_99"], e["off_max"], e["boundary_max"]))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(report, f, indent=1)
    return 0


def present_figures(path):
    """The presented camera's figures from one FILE.present.csv."""
    rows = []
    with open(path) as f:
        for r in csv.DictReader(f):
            rows.append((int(r["t_ns"]), int(r["frame"]), float(r["phase"]), r["new"] == "1",
                         (float(r["x"]), float(r["y"]), float(r["z"])), (float(r["px"]), float(r["py"]),
                                                                         float(r["pz"]))))
    pos_of = {}
    for r in rows:
        pos_of[r[1]] = r[5]
    intervals = [(rows[j][0] - rows[j - 1][0]) / 1e6 for j in range(1, len(rows))]
    steps, judders, offs, boundary = [], [], [], 0.0
    per = {}

    def steady(n):
        moves = []
        for k in range(n - 1, n + 3):
            a, b = pos_of.get(k - 1), pos_of.get(k)
            if a is None or b is None:
                return False
            moves.append(sub(b, a))
        lengths = [norm(m) for m in moves]
        return min(lengths) > 0.01 and max(lengths) < 1.2 * min(lengths) and max(lengths) <= MAX_STEP and all(
            dot(moves[0], m) > 0.95 * lengths[0] * norm(m) for m in moves)

    for j in range(1, len(rows)):
        a, b = rows[j - 1], rows[j]
        if b[1] - a[1] > 1:
            continue
        step = norm(sub(b[4], a[4]))
        if step > MAX_STEP:
            continue  # a cut
        steps.append(step)
        per.setdefault(b[1], []).append(step)
        if b[1] != a[1]:
            boundary = max(boundary, step)
        segs = [(pos_of[k], pos_of[k + 1]) for k in (b[1] - 1, b[1])
                if k in pos_of and k + 1 in pos_of and norm(sub(pos_of[k + 1], pos_of[k])) <= MAX_STEP]
        if segs:
            offs.append(min(segment_distance(b[4], x, y) for x, y in segs))
    for n, st in per.items():
        total = sum(st)
        if total > 1e-3 and len(st) > 1 and steady(n):
            judders.append(len(st) * sum(x * x for x in st) / (total * total))
    seconds = (rows[-1][0] - rows[0][0]) / 1e9 if len(rows) > 1 else 0.0
    return {"presents": len(rows), "per_second": len(rows) / seconds if seconds else 0.0,
            "interval_median": q(intervals, 0.5), "interval_1": q(intervals, 0.01), "interval_99": q(intervals, 0.99),
            "interval_max": max(intervals) if intervals else 0.0,
            "step_median": q(steps, 0.5), "step_max": max(steps) if steps else 0.0,
            "judder_mean": statistics.mean(judders) if judders else 0.0, "judder_99": q(judders, 0.99),
            "off_99": q(offs, 0.99), "off_max": max(offs) if offs else 0.0, "boundary_max": boundary}


def run(args):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import bench  # noqa: E402
    from level_smoke import windows_path, kill_leftovers  # noqa: E402
    configs = {"predict": [], "hold": ["--hold-camera-on-foot"]}
    os.makedirs(args.runs, exist_ok=True)
    results = []
    for level in [x.strip() for x in args.levels.split(",") if x.strip()]:
        for fps in args.fps.split(","):
            for config in args.configs.split(","):
                name = "%s-%s-%s" % (level, fps, config)
                rd = os.path.join(args.runs, name)
                shutil.rmtree(rd, ignore_errors=True)
                os.makedirs(rd)
                if args.template:
                    shutil.copytree(args.template, os.path.join(rd, "user"))
                else:
                    os.makedirs(os.path.join(rd, "user"))
                rw = windows_path(rd)
                cmd = [args.exe, "--user", rw + "\\user", "--level", level, "--exit-after", str(args.frames),
                       "--press", bench.bench_script(level, args.frames), "--smooth-motion", "--latency",
                       "--camera-log", "camera.csv", "--fps", fps, "--no-vsync", "--window-size", "1280x720",
                       "--perf-log", rw + "\\perf.csv"] + configs[config] + args.extra.split() + [args.disc]
                t0 = time.monotonic()
                with open(os.path.join(rd, "out.txt"), "w") as out:
                    try:
                        code = subprocess.run(cmd, cwd=rd, stdout=out, stderr=subprocess.STDOUT,
                                              timeout=args.timeout).returncode
                    except subprocess.TimeoutExpired:
                        kill_leftovers(rw)
                        code = "timeout"
                text = open(os.path.join(rd, "out.txt"), errors="replace").read()
                last = {}
                for pattern, key in ((r"turning input ([0-9.]+) ms old on average, ([0-9.]+) ms at most", "turn"),
                                     (r"motion on screen ([0-9.]+) ms after it arrived on average, ([0-9.]+)", "mouse"),
                                     (r"snap: game frames' views ([0-9.]+) degrees .*?, ([0-9.]+) at most", "snap"),
                                     (r"camera: position on screen ([0-9.]+) ms old on average, ([0-9.]+) ms", "age"),
                                     (r"frames: ([0-9.]+)/s from the game .*?, ([0-9.]+)/s redrawn", "rate")):
                    found = re.findall(pattern, text)
                    if found:
                        last[key] = [float(x) for x in found[len(found) // 2]]  # a mid-run report
                        last[key + "_all"] = [[float(x) for x in f] for f in found]
                pres = os.path.join(rd, "camera.csv.present.csv")
                fig = present_figures(pres) if os.path.exists(pres) else {}
                results.append({"run": name, "exit": code, "wall_s": round(time.monotonic() - t0, 1),
                                "latency": last, "present": fig})
                print(name, code, last.get("turn"), last.get("rate"), fig.get("judder_mean"), fig.get("step_max"),
                      flush=True)
    with open(os.path.join(args.runs, "summary.json"), "w") as f:
        json.dump(results, f, indent=1)
    lines = ["| run | game/s | redrawn/s | turning input age ms (mean, max; worst report) | snap deg (mean, max) | "
             "camera age ms (mean) | presents/s | interval ms (1%, median, 99%, max) | judder mean | judder 99% | "
             "step max | off path max |", "|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in results:
        lt, pr = r["latency"], r["present"]
        worst = max((x[1] for x in lt.get("turn_all", [])), default=0.0)
        lines.append("| %s | %s | %s | %s | %s | %s | %.0f | %.2f, %.2f, %.2f, %.1f | %.2f | %.2f | %.4f | %.4f |" % (
            r["run"], lt.get("rate", ["-"])[0], lt.get("rate", ["-", "-"])[1],
            ("%.2f, %.2f; %.2f" % (lt["turn"][0], lt["turn"][1], worst)) if "turn" in lt else "-",
            ("%.4f, %.4f" % tuple(lt["snap"])) if "snap" in lt else "-",
            ("%.2f" % lt["age"][0]) if "age" in lt else "-", pr.get("per_second", 0), pr.get("interval_1", 0),
            pr.get("interval_median", 0), pr.get("interval_99", 0), pr.get("interval_max", 0),
            pr.get("judder_mean", 0), pr.get("judder_99", 0), pr.get("step_max", 0), pr.get("off_max", 0)))
    with open(os.path.join(args.runs, "summary.md"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    return 0


def frames(args):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import concurrent.futures
    import golden  # noqa: E402
    from level_smoke import CAMPAIGN, level_id, windows_path, kill_leftovers  # noqa: E402
    levels = list(CAMPAIGN) if args.levels == "all" else [level_id(x.strip()) for x in args.levels.split(",")]
    os.makedirs(args.runs, exist_ok=True)

    def one(level):
        start = args.start
        end = start + args.count
        rd = os.path.join(args.runs, level)
        shutil.rmtree(rd, ignore_errors=True)
        os.makedirs(rd)
        if args.template:
            shutil.copytree(args.template, os.path.join(rd, "user"))
        else:
            os.makedirs(os.path.join(rd, "user"))
        rw = windows_path(rd)
        cmd = [args.exe, "--lockstep", "--user", rw + "\\user", "--level", level, "--exit-after", str(end),
               "--press", golden.golden_script(level, end), "--smooth-motion", "--blend-test", "0,0.25,0.5,0.75,1",
               "--blend-test-from", str(start), "--dump-frames", rw + "\\dump", "--dump-every", str(args.every),
               "--window-size", args.size, "--blend-test-what", args.what, "--block-log", rw + "\\blocks.csv"]
        cmd += (args.extra.split() if args.extra else []) + [args.disc]
        with open(os.path.join(rd, "out.txt"), "w") as out:
            try:
                code = subprocess.run(cmd, cwd=rd, stdout=out, stderr=subprocess.STDOUT,
                                      timeout=args.timeout).returncode
            except subprocess.TimeoutExpired:
                kill_leftovers(rw)
                code = "timeout"
        return level, code, rd

    rows_out = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for level, code, rd in pool.map(one, levels):
            res = {"level": level, "exit": code}
            path = os.path.join(rd, "dump", "blend_test.csv")
            game_prev = {}
            own_bad, own_n, ratios, near, tiles = 0, 0, [], [], []
            worst = (0.0, None)
            if os.path.exists(path):
                with open(path) as f:
                    for r in csv.DictReader(f):
                        frame = int(r["frame"])
                        if r["alpha"] == "game":
                            game_prev[frame] = float(r["mad_vs_prev"]) if r["mad_vs_prev"] else -1.0
                            continue
                        a = float(r["alpha"])
                        if a == 1.0:
                            own_n += 1
                            own_bad += float(r["mad_vs_own"]) != 0.0 or int(r["differ_vs_own"]) != 0
                        elif a == 0.0:
                            g = game_prev.get(frame, -1.0)
                            if g > 0.5 and r["mad_vs_prev"] and float(r["mad_vs_prev"]) >= 0:
                                ratios.append(float(r["mad_vs_prev"]) / g)
                        elif r.get("mad_nearest") and float(r["mad_nearest"]) >= 0:
                            near.append(float(r["mad_nearest"]))
                            t = float(r["tile_excess_max"])
                            tiles.append(t)
                            if t > worst[0]:
                                worst = (t, "%d@%s" % (frame, r["alpha"]))
            text = open(os.path.join(rd, "out.txt"), errors="replace").read()
            checks = re.findall(r"blend checks: .*", text)
            vertex = {}
            for kind, med, p99, mx in re.findall(r"judder (\w+)\s*:.*?move per update median (\S+), 99% (\S+), "
                                                  r"blended max ([^\s,]+)", text):
                vertex[kind] = {"move_median": float(med), "move_99": float(p99), "blended_max": float(mx)}
            res["vertex"] = vertex
            res.update({"alpha1_frames": own_n, "alpha1_not_identical": own_bad,
                        "alpha0_vs_prev_ratio_median": q(ratios, 0.5), "alpha0_vs_prev_ratio_90": q(ratios, 0.9),
                        "mid_nearest_mean": statistics.mean(near) if near else 0.0,
                        "mid_tile_nearest_99": q(tiles, 0.99), "mid_tile_nearest_max": max(tiles) if tiles else 0.0,
                        "worst": worst[1], "checks": checks[-1] if checks else None})
            rows_out.append(res)
            print(res, flush=True)
    with open(os.path.join(args.runs, "frames.json"), "w") as f:
        json.dump(rows_out, f, indent=1)
    lines = ["| level | exit | alpha 1 frames | not identical | alpha 0 vs frame before (median, 90%) | between: "
             "nearer-frame difference mean | tile excess 99% | tile excess max (frame@alpha) |",
             "|---|---|---|---|---|---|---|---|"]
    for r in rows_out:
        lines.append("| %s | %s | %d | %d | %.2f, %.2f | %.3f | %.2f | %.2f (%s) |" % (
            r["level"], r["exit"], r["alpha1_frames"], r["alpha1_not_identical"], r["alpha0_vs_prev_ratio_median"],
            r["alpha0_vs_prev_ratio_90"], r["mid_nearest_mean"], r["mid_tile_nearest_99"], r["mid_tile_nearest_max"],
            r["worst"]))
    lines += ["", "Matrix checks per level:"] + ["- %s: %s" % (r["level"], r["checks"]) for r in rows_out]
    lines += ["", "Vertex-blended elements, the furthest one moved in an update (how far a redraw can stretch it), "
              "per level:"] + ["- %s: %s" % (r["level"], ", ".join(
                  "%s median %.3g, 99%% %.3g, max %.3g" % (k, v["move_median"], v["move_99"], v["blended_max"])
                  for k, v in r["vertex"].items()) or "none") for r in rows_out]
    with open(os.path.join(args.runs, "frames.md"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sp = ap.add_subparsers(dest="action", required=True)
    a = sp.add_parser("sim")
    a.add_argument("runs", nargs="+", help="run folders holding camera.csv, or the files")
    a.add_argument("--fps", default="144,240,500")
    a.add_argument("--json")
    b = sp.add_parser("present")
    b.add_argument("files", nargs="+")
    b.add_argument("--json")
    c = sp.add_parser("run")
    c.add_argument("--exe", required=True)
    c.add_argument("--disc", required=True)
    c.add_argument("--runs", required=True)
    c.add_argument("--template")
    c.add_argument("--levels", default="6_2,3_3,6_1")
    c.add_argument("--fps", default="144,240,max")
    c.add_argument("--configs", default="predict,hold")
    c.add_argument("--frames", type=int, default=2700)
    c.add_argument("--timeout", type=float, default=600)
    c.add_argument("--extra", default="")
    d = sp.add_parser("frames")
    d.add_argument("--exe", required=True)
    d.add_argument("--disc", required=True)
    d.add_argument("--runs", required=True)
    d.add_argument("--template")
    d.add_argument("--levels", default="all")
    d.add_argument("--from", dest="start", type=int, default=1000)
    d.add_argument("--count", type=int, default=600)
    d.add_argument("--every", type=int, default=150, help="pictures every this many frames")
    d.add_argument("--size", default="960x720")
    d.add_argument("--jobs", type=int, default=2)
    d.add_argument("--extra", help="more options for every run, space-separated")
    d.add_argument("--what", default="objects,camera", help="--blend-test-what: what the redraws move. Not turn by "
                   "default: play never blends turning, and the test's turn, slerped across a scripted snap of the "
                   "view, looks where the frame drew nothing")
    d.add_argument("--timeout", type=float, default=1800)
    args = ap.parse_args()
    return {"sim": sim, "present": present, "run": run, "frames": frames}[args.action](args)


if __name__ == "__main__":
    sys.exit(main())
