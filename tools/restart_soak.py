#!/usr/bin/env python3
"""Checks that the in-place restart leaks nothing: many restarts in one headless --lockstep run.

    python3 tools/restart_soak.py --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' \\
        [--restarts 200] [--every 300] [--level 1 | --levels 12,9,9,3] [--wide] [--real-time] [--warmup 20]
        [--run DIR]

The run uses --restart-every: every --every frames the settings' level select starts campaign level --level, so the
game's program starts again in place (pc/main/inplace_restart.cpp) and loads that level. --levels changes between
levels instead, in turn (the first is also where the run starts), as a player using the level select does. --wide
plays at 1920x1080 with aspect = fill, so the wide pass runs (it takes and puts back game memory each frame), and
--real-time drops --lockstep, so disc reads end on Aurora's worker while the game runs, as in a player's game (a
restart every 1500 frames then takes 25 seconds, so give it fewer: --restarts 40). Every run checks the disc reads
(--check-disc-reads): one whose bytes changed before the game saw it end fails the run. After each restart the game
logs its private bytes, its handle count, the graphics memory it uses (DXGI's count for the process) and the bytes
and blocks in use in its heaps (malloc and new). After --warmup restarts, each must stay flat: the average of the
last 10 restarts may be at most --max-bytes (1 MB) of private bytes or graphics memory, --max-heap-bytes (256 KB) of
heap bytes in use and --max-handles handles above the average of the 10 after the warm-up. The heap bytes are the
finest measure of a leak: private bytes also take the steps of pools that grow now and then to a bigger size and stay
there (the allocators', Dawn's and the graphics driver's), so for private bytes and graphics memory the two biggest
rises from one restart to the next are left out (a leak grows at every restart, or most). Private bytes still count:
they are where a leak outside the heaps shows (memory from VirtualAlloc, the driver's).

Prints the numbers per restart (every 10th, and the first and last) and the growth, and writes them all to
RUN/usage.csv. Exit code 0 if it passes, 1 if something grew or the run failed.
"""

import argparse
import os
import re
import subprocess
import sys
import time

USAGE = re.compile(r"restart in place (\d+): private (\d+) bytes, (\d+) handles, graphics memory (\d+) bytes; "
                   r"heaps: (\d+) bytes in (\d+) blocks, (\d+) committed")


def windows_path(path):
    return subprocess.check_output(["wslpath", "-w", path], text=True).strip()


def kill(run_win):
    subprocess.run(["powershell.exe", "-NoProfile", "-Command",
                    "Get-CimInstance Win32_Process | ? { $_.CommandLine -like '*%s*' } | "
                    "%% { Stop-Process -Id $_.ProcessId -Force }" % run_win.replace("'", "''")],
                   capture_output=True)


STEPS = 2  # private bytes and graphics memory: rises left out (a pool growing to a new size)


def average(rows, column):
    return sum(r[column] for r in rows) / len(rows)


def growth(rows, warmup, column, steps=0):
    """How much a column grew after the warm-up: the average of the last 10 restarts less the average of the 10 after
    the warm-up, without the `steps` biggest rises from one restart to the next (a pool that grew once to a bigger
    size and stays: a leak grows a little at every restart, or most)."""
    after = rows[warmup:warmup + 10]
    last = rows[-10:]
    grown = average(last, column) - average(after, column)
    if steps:
        span = rows[warmup + 9:len(rows) - 9]
        rises = sorted((b[column] - a[column] for a, b in zip(span, span[1:])), reverse=True)
        grown -= sum(x for x in rises[:steps] if x > 0)
    return grown


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", required=True, help="moh_frontline.exe (a WSL path)")
    ap.add_argument("--disc", required=True, help="the disc image, as a Windows path")
    ap.add_argument("--restarts", type=int, default=200)
    ap.add_argument("--every", type=int, default=300, help="frames between restarts")
    ap.add_argument("--level", type=int, default=1, help="the campaign level each restart starts (1-19)")
    ap.add_argument("--levels", help="campaign levels to change between, in turn: L1,L2,... (1-19)")
    ap.add_argument("--wide", action="store_true", help="1920x1080 with aspect = fill: the wide pass runs")
    ap.add_argument("--real-time", action="store_true", help="without --lockstep")
    ap.add_argument("--warmup", type=int, default=20, help="restarts before growth is counted")
    ap.add_argument("--max-bytes", type=int, default=1 << 20)
    ap.add_argument("--max-handles", type=int, default=10)
    ap.add_argument("--max-heap-bytes", type=int, default=256 << 10)
    ap.add_argument("--run", default=os.path.join(os.getcwd(), "build", "restart_soak"),
                    help="the run's folder (best on a Windows drive)")
    ap.add_argument("--timeout", type=int, default=3600, help="seconds")
    args = ap.parse_args()

    os.makedirs(os.path.join(args.run, "user"), exist_ok=True)
    run_win = windows_path(args.run)
    frames = args.every * (args.restarts + 1) + args.every // 2
    levels = [int(x) for x in args.levels.split(",")] if args.levels else [args.level]
    # The run starts at the first level; each restart starts the next.
    cycle = levels[1:] + levels[:1] if len(levels) > 1 else levels
    cmd = [os.path.abspath(args.exe), "--headless"] + ([] if args.real_time else ["--lockstep"]) + [
        "--user", run_win + "\\user", "--level", str(levels[0]),
        "--restart-every", "%d:%s" % (args.every, ",".join(str(n) for n in cycle)), "--exit-after", str(frames),
        "--check-disc-reads"]
    if args.wide:
        cmd += ["--window-size", "1920x1080", "--aspect", "fill"]
    cmd.append(args.disc)
    rows = []
    changed = []  # disc reads whose bytes changed before the game saw them end
    start = time.monotonic()
    with open(os.path.join(args.run, "out.txt"), "w") as out:
        proc = subprocess.Popen(cmd, cwd=args.run, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                errors="replace", bufsize=1)
        try:
            for line in proc.stdout:
                out.write(line)
                if "a read's bytes changed" in line:
                    changed.append(line.strip())
                    print(line.strip(), flush=True)
                m = USAGE.search(line)
                if m:
                    row = tuple(int(x) for x in m.groups())
                    rows.append(row)
                    n = row[0]
                    if n == 1 or n % 10 == 0:
                        print("restart %4d: private %7.1f MB, %5d handles, graphics %7.1f MB, heap %7.2f MB in %d "
                              "blocks  (%.0f s)" % (n, row[1] / 2**20, row[2], row[3] / 2**20, row[4] / 2**20, row[5],
                                                    time.monotonic() - start), flush=True)
                if time.monotonic() - start > args.timeout:
                    print("timed out", flush=True)
                    kill(run_win)
                    break
            proc.wait(60)
        except KeyboardInterrupt:
            kill(run_win)
            raise
    with open(os.path.join(args.run, "usage.csv"), "w") as f:
        f.write("restart,private_bytes,handles,graphics_bytes,heap_bytes,heap_blocks,heap_committed\n")
        for r in rows:
            f.write("%d,%d,%d,%d,%d,%d,%d\n" % r)
    if proc.returncode != 0:
        print("the run failed (exit code %s): %s" % (proc.returncode, os.path.join(args.run, "out.txt")))
        return 1
    if changed:
        print("FAIL: %d disc reads had their bytes changed before the game saw them end" % len(changed))
        return 1
    if len(rows) < args.restarts:
        print("only %d restarts of %d" % (len(rows), args.restarts))
        return 1
    after = rows[args.warmup:args.warmup + 10]
    last = rows[-10:]
    growth_ = {
        "private bytes": (growth(rows, args.warmup, 1, STEPS), args.max_bytes),
        "handles": (growth(rows, args.warmup, 2), args.max_handles),
        "graphics bytes": (growth(rows, args.warmup, 3, STEPS), args.max_bytes),
        "heap bytes in use": (growth(rows, args.warmup, 4), args.max_heap_bytes),
        "heap blocks in use": (growth(rows, args.warmup, 5), None),
    }
    print("restart %d: private %.1f MB, %d handles, graphics %.1f MB" % (
        rows[-1][0], rows[-1][1] / 2**20, rows[-1][2], rows[-1][3] / 2**20))
    failed = False
    for name, (grown, bound) in growth_.items():
        ok = bound is None or grown <= bound
        failed |= not ok
        print("%s: %+.0f from restarts %d-%d to %d-%d%s%s%s" % (
            name, grown, after[0][0], after[-1][0], last[0][0], last[-1][0],
            " without the %d biggest steps" % STEPS if name in ("private bytes", "graphics bytes") else "",
            "" if bound is None else " (at most %d)" % bound, "" if ok else "  GREW"))
    print("FAIL" if failed else "PASS")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
