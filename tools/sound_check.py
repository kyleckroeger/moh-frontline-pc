#!/usr/bin/env python3
"""Sound against the original (stage 7 of the verification): which sounds the game starts and stops, and with
what pitch, volume and pan, update by update, in the original in Dolphin and in the port in the same game state.

The decomp's parity trace prints, with PT_SOUND (the port: --trace-sound), a line per voice of EA's sound system
whenever what it plays changes: "PT u N v=VOICE st=STATE h=HANDLE patch=P bank=B rm=RENDER type=FORMAT rate=HZ
pitch=P vol=V dry=D az=AZIMUTH fx=SEND", and for a voice the DSP plays its AX voice: "ax=STATE ratio=SRC
mix=L,R,S,AL,AR,AS ve=VOLUME" (research/probes/parity_trace.cpp).

  tools/sound_check.py dolphin --decomp DECOMP --work WORK [--routes R,...] [--until N]
      Builds each route's parity image with PT_SOUND and runs it in Dolphin: WORK/snd_ROUTE.log.

  tools/sound_check.py port --exe EXE --disc DISC --runs RUNS --work WORK [--routes ...] [--template DIR]
      Plays each route on the port (headless, lockstep, the Dolphin run's disc reads and slow frames as its
      schedule) with --trace-sound: RUNS/ROUTE/trace.txt.

  With --timing (dolphin and port, and --prefix to keep those logs apart, e.g. tim_) the Dolphin run also has the
  decomp's PT_TIMING lines: when, in the CPU's time, the pad was read after the retrace, AX's last frame and the
  REAL timer's last tick came and the sound driver's frame count (X), each disc read was issued (R) and ended
  (D ... t=), and the game's main thread entered the sound system (K). The port, given them as its schedule,
  waits for those times, the time the original's code took on the GameCube's CPU, which lockstep counts as none.

  tools/sound_check.py compare --runs RUNS --work WORK [--routes ...] [--show N]
      Per route: the sound lines both have, the same update and the same text, and those that differ: a field
      that differs (by field), a line only one side has at that update, and how many of those the other side
      has within a few updates (a timing difference). Prints the first --show differences.
"""
import argparse
import collections
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import parity_check  # noqa: E402
from level_smoke import CRASH, windows_path, kill_leftovers  # noqa: E402

N = re.compile(r"PT (\d+) N v=(\d+) (.*?)\s*$")
UNTIL = 7400


def sound_lines(path, end):
    """[(boot, update, voice, text)] of a log's or a trace's N lines, to update `end` of the last boot."""
    out, boot = [], -1
    with open(path, errors="replace") as f:
        for line in f:
            at = line.find("PT ")
            if at < 0:
                continue
            words = line[at:].split()
            if words[2:3] == ["B"]:
                boot += 1
                continue
            m = N.match(line, at)
            if m and int(m.group(1)) <= end:
                out.append((max(boot, 0), int(m.group(1)), int(m.group(2)), m.group(3)))
    return out


def fields(text):
    return dict(w.split("=", 1) for w in text.split() if "=" in w)


def compare(a, b, show, near=6):
    """A report on two lists of sound lines."""
    ka = {(x[0], x[1], x[2]): x[3] for x in a}
    kb = {(x[0], x[1], x[2]): x[3] for x in b}
    same = sum(1 for k in ka if kb.get(k) == ka[k])
    by_field = collections.Counter()
    examples = []
    only = {"dolphin": [], "port": []}
    for k in sorted(set(ka) | set(kb)):
        if k in ka and k in kb:
            if ka[k] != kb[k]:
                fa, fb = fields(ka[k]), fields(kb[k])
                diff = sorted(f for f in set(fa) | set(fb) if fa.get(f) != fb.get(f))
                for f in diff:
                    by_field[f] += 1
                examples.append("%d %6d v=%-2d %s: dolphin %s / port %s" % (
                    k[0], k[1], k[2], ",".join(diff), " ".join("%s=%s" % (f, fa.get(f)) for f in diff),
                    " ".join("%s=%s" % (f, fb.get(f)) for f in diff)))
        elif k in ka:
            only["dolphin"].append(k)
        else:
            only["port"].append(k)
    # A line one side has at another update nearby: the same change, at another time.
    shifted = collections.Counter()
    for side, mine, other in (("dolphin", ka, kb), ("port", kb, ka)):
        for k in only[side]:
            for d in range(1, near + 1):
                hit = next((s for s in (d, -d) if other.get((k[0], k[1] + s, k[2])) == mine[k]), None)
                if hit is not None:
                    shifted[(side, hit)] += 1
                    break
            else:
                examples.append("%d %6d v=%-2d only in %s: %s" % (k[0], k[1], k[2], side, mine[k]))
    examples.sort(key=lambda e: (int(e.split()[0]), int(e.split()[1])))
    return dict(dolphin=len(ka), port=len(kb), same=same, by_field=by_field, only_dolphin=len(only["dolphin"]),
                only_port=len(only["port"]), shifted=shifted, examples=examples[:show], differences=len(examples))


def cmd_dolphin(args):
    for route in args.routes:
        script, level = parity_check.ROUTES[route]
        build = os.path.join(args.decomp, "build", "snd")
        os.makedirs(build, exist_ok=True)
        cpp = os.path.join(build, route + ".cpp")
        elf = os.path.join(build, route + "_snd.elf")
        subprocess.run([sys.executable, "research/tools/input_script.py", script, cpp], cwd=args.decomp, check=True,
                       stdout=subprocess.DEVNULL)
        probes = [cpp, "research/probes/clock_probe.cpp", "research/probes/arena_probe.cpp"]
        if level:
            probes.append("research/probes/levels/level_%s.cpp" % level)
        probes.append("research/probes/parity_trace.cpp")
        subprocess.run([sys.executable, "research/tools/add_probes.py"] + probes
                       + ["--define", "PT_SOUND"] + (["--define", "PT_TIMING"] if args.timing else [])
                       + ["--include", "include/dolsdk2001", "--output", elf],
                       cwd=args.decomp, check=True, stdout=subprocess.DEVNULL)
        start = time.monotonic()
        subprocess.run([sys.executable, "research/tools/dolphin_boot.py", "run", "--work", args.work, elf,
                        "--secs", str(args.secs), "--until", str(args.until), "--tag", args.prefix + route],
                       cwd=args.decomp, capture_output=True, text=True)
        n = len(sound_lines(os.path.join(args.work, "%s%s.log" % (args.prefix, route)), args.until))
        print("%-16s %d sound lines, %.0f s" % (route, n, time.monotonic() - start), flush=True)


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
    lines = parity_check.pt_lines(os.path.join(args.work, "%s%s.log" % (args.prefix, route)))
    with open(os.path.join(run, "schedule.txt"), "w", newline="\n") as f:
        f.write(parity_check.dvd_schedule(lines))
    w = windows_path(run)
    cmd = [args.exe, "--headless", "--lockstep", "--user", w + "\\user", "--exit-after", str(args.until + 2500),
           "--input-script", w + "\\route.txt", "--trace", w + "\\trace.txt", "--trace-sound",
           "--dvd-schedule", w + "\\schedule.txt"] + (["--trace-timing"] if args.timing else []) + args.extra.split()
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
    return "%-16s %.0f s%s" % (route, time.monotonic() - start, ", " + crash if crash else "")


def cmd_port(args):
    os.makedirs(args.runs, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for line in pool.map(lambda r: run_port(args, r), args.routes):
            print(line, flush=True)


def cmd_compare(args):
    total = collections.Counter()
    for route in args.routes:
        log = os.path.join(args.work, "%s%s.log" % (args.prefix, route))
        trace = os.path.join(args.runs, route, "trace.txt")
        if not os.path.exists(log) or not os.path.exists(trace):
            print("%s: no run" % route)
            continue
        a, b = sound_lines(log, args.until), sound_lines(trace, args.until)
        r = compare(a, b, args.show)
        print("%-16s dolphin %d, port %d lines; %d the same; %d differ%s" % (
            route, r["dolphin"], r["port"], r["same"], r["differences"],
            (": fields " + ", ".join("%s %d" % kv for kv in r["by_field"].most_common())) if r["by_field"] else ""))
        if r["shifted"]:
            print("    at another update: " + ", ".join("%s %+d: %d" % (s, d, n) for (s, d), n in
                                                        sorted(r["shifted"].items())))
        for e in r["examples"]:
            print("    " + e)
        total["same"] += r["same"]
        total["dolphin"] += r["dolphin"]
    print("all: %d of %d Dolphin sound lines the same in the port" % (total["same"], total["dolphin"]))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("action", choices=["dolphin", "port", "compare"])
    ap.add_argument("--routes", default="route_menu,m1_opening,route_1_2,route_2_1,route_3_2,route_4_3,route_5_2,"
                                        "route_6_2")
    ap.add_argument("--decomp")
    ap.add_argument("--work")
    ap.add_argument("--until", type=int, default=UNTIL, help="the last update compared (and run in Dolphin)")
    ap.add_argument("--secs", type=int, default=900)
    ap.add_argument("--exe")
    ap.add_argument("--disc")
    ap.add_argument("--runs")
    ap.add_argument("--template")
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--timeout", type=float, default=900)
    ap.add_argument("--show", type=int, default=12)
    ap.add_argument("--prefix", default="snd_", help="the Dolphin logs' names: WORK/PREFIXROUTE.log")
    ap.add_argument("--timing", action="store_true",
                    help="dolphin, port: the decomp's PT_TIMING (the port: --trace-timing): when the pad was read, "
                         "AX's frames and the timer's ticks came, disc reads were issued and the game called the "
                         "sound system, in the CPU's time (X, R, K lines), and the port waits for those times")
    ap.add_argument("--extra", default="", help="port: more options for the port (e.g. --trace-timing)")
    args = ap.parse_args()
    args.routes = [r for r in args.routes.split(",") if r]
    {"dolphin": cmd_dolphin, "port": cmd_port, "compare": cmd_compare}[args.action](args)


if __name__ == "__main__":
    main()
