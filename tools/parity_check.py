#!/usr/bin/env python3
"""Parity check: play the decomp's route scripts on the port and compare its parity trace with the
original's, recorded in Dolphin (docs/TESTING.md, "Parity runs"), so that a change is checked against the
original without starting Dolphin.

  tools/parity_check.py import --logs DIR [--ref REF] [--routes ...]
      Reads Dolphin's logs DIR/ROUTE_a.log and DIR/ROUTE_b.log (two runs of each route, from the
      decomp's dolphin_boot.py run --tag ROUTE_a / ROUTE_b), checks that the two are the same,
      writes the reference trace REF/ROUTE.txt (only the PT and SLIP lines) and the digest
      tests/parity/ROUTE.txt.

  tools/parity_check.py check --exe EXE --disc DISC --runs DIR [--ref REF] [--routes ...] [--jobs 3]
      Plays each route on the port (headless, lockstep, the route's script and level, each disc read
      ending at the update it ended at in Dolphin and each frame taking as many retraces: --dvd-schedule) and compares its trace with REF's
      (tools/trace_compare.py, every field exact unless --tol says otherwise), or without REF, with
      the digest's per-segment hashes. Prints a line per route, and the differences beyond
      tests/parity/expected.txt, which lists the differences known and explained. Exit status 1 if
      there is one.

  tools/parity_check.py list
      The routes: 27 levels (19 single-player, 8 two-player matches), the menus and quitting a mission.

A digest (tests/parity/ROUTE.txt) holds no game data: the disc-read schedule (when each read ended,
in updates and retraces, and the frames that took longer than three retraces), and per segment of the trace (between level and game-state markers) its
marker, its length and a hash of its records.
"""
import argparse
import base64
import collections
import concurrent.futures
import hashlib
import os
import shutil
import subprocess
import sys
import threading
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pipeline_seed  # noqa: E402
import trace_compare  # noqa: E402
from level_smoke import CRASH, STALL, windows_path, kill_leftovers  # noqa: E402

# The mouse turns the recordings were made with, whatever settings.ini defaults to now.
PINNED_MOUSE = ["--mouse-sensitivity", "2.5", "--aim-sensitivity", "1", "--scope-sensitivity", "1"]

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIGESTS = os.path.join(ROOT, "tests", "parity")
EXPECTED = os.path.join(DIGESTS, "expected.txt")
DECOMP = os.path.join(ROOT, "extern", "decomp")
FORMAT = 1

_SP = ["1_2", "1_4", "2_1", "2_2", "2_3", "3_1", "3_2", "3_3", "4_1", "4_2", "4_3", "5_1", "5_2", "5_3", "5_4",
       "6_1", "6_2"]
# name: (script in the decomp, --route-level or None)
ROUTES = collections.OrderedDict(
    [("m1_opening", ("research/probes/scripts/m1_opening.txt", None))]
    + [("route_" + l, ("research/movies/route_%s.txt" % l, l)) for l in _SP]
    + [("route_carry_1_3", ("research/movies/route_carry_1_3.txt", "1_3_carry"))]
    + [("route_7_%d" % i, ("research/movies/route_7_%d.txt" % i, "7_%d" % i)) for i in range(1, 9)]
    + [("route_menu", ("research/movies/route_menu.txt", None)),
       ("route_quit_1_2", ("research/movies/route_quit_1_2.txt", "1_2"))])
# Full playthroughs: routes the bot made (pc/parity/bot.cpp, tools/route_bot.py), kept in this repo
# (tests/parity/full/full_LEVEL.txt; "@" marks a path in this repo), each from boot to the level's end.
FULL = os.path.join(DIGESTS, "full")
for _name in sorted(os.listdir(FULL)) if os.path.isdir(FULL) else []:
    if _name.startswith("full_") and _name.endswith(".txt"):
        _level = _name[len("full_"):-len(".txt")]
        # full_M_S_carry: played with M_(S-1) won before (--route-level M_S_carry)
        ROUTES[_name[:-4]] = ("@tests/parity/full/" + _name, "1_3_carry" if _level == "1_3" else
                              None if _level == "6_1" else _level)
SKIP = ("D",)


def script_path(args, route):
    """A route's script: in the decomp, or ("@...") in this repo."""
    script = ROUTES[route][0]
    return os.path.join(ROOT, script[1:]) if script.startswith("@") else os.path.join(args.decomp, script)  # disc reads: the port ends them on Dolphin's schedule, so they only echo it


def script_end(path):
    """The last update the script sets the pad at (input_script.py's parse, in short)."""
    cursor, last = 0, 0
    for line in open(path):
        words = line.split("#")[0].split()
        if not words:
            continue
        op = words[0].lower()
        if op == "at":
            cursor = int(words[1])
        elif op == "wait":
            cursor += int(words[1])
        elif op in ("press", "hold"):
            cursor += int(words[2]) if len(words) > 2 else 6
            if op == "press":
                cursor += 6
        elif op in ("stick", "cstick"):
            cursor += int(words[3])
        elif op in ("trigger", "pad"):
            cursor += int(words[2 if op == "trigger" else 1])
        last = max(last, cursor)
    return last


def pt_lines(path):
    """A Dolphin log's or a port trace's PT and SLIP lines, without Dolphin's prefixes."""
    out = []
    with open(path, errors="replace") as f:
        for line in f:
            at = line.find("PT ")
            if at < 0:
                at = line.find("SLIP ")
            if at >= 0:
                out.append(line[at:].rstrip("\r\n"))
    return out


def trim(lines, end):
    """The lines up to update `end` of the last start of the program (B), and only whole updates."""
    boots = [i for i, l in enumerate(lines) if l.split()[2:3] == ["B"]]
    last = boots[-1] if boots else 0
    out = lines[:last]
    for l in lines[last:]:
        w = l.split()
        if w[0] == "PT" and int(w[1]) > end:
            break
        out.append(l)
    return out


def last_update(lines):
    for l in reversed(lines):
        w = l.split()
        if w[0] == "PT":
            return int(w[1])
    return -1


def parse_lines(lines):
    """trace_compare's records and slips, from lines."""
    records, slips = [], []
    for number, line in enumerate(lines, 1):
        m = trace_compare.LINE.search(line)
        if m:
            if m.group(2) not in SKIP:
                records.append(trace_compare.Record(int(m.group(1)), m.group(2), m.group(3), m.group(0).strip(),
                                                    number))
            continue
        s = trace_compare.SLIP.search(line)
        if s:
            slips.append((int(s.group(1)), int(s.group(2))))
    return records, slips


def segment_hashes(lines):
    """[(marker, marker's update, records, hash)] of a trace's segments, D records left out."""
    records, _ = parse_lines(lines)
    out = []
    for marker, update, recs in trace_compare.segments(records):
        h = hashlib.sha1()
        for r in recs:
            fields = " ".join("%s=%s" % (k, v) for k, v in r.fields if (r.kind, k) not in trace_compare.IGNORED)
            h.update(("%d %s %s\n" % (r.update - update, r.kind, fields)).encode())
        out.append((marker, update, len(recs), h.hexdigest()[:16]))
    return out


def dvd_schedule(lines):
    """The B, D, X, K and SLIP lines, as text: the port's --dvd-schedule ends disc reads and holds frames by them (and
    with the decomp's PT_TIMING, by the X and K lines, reads the pad and calls the sound system when it did there, and
    keeps AX's frames where they were)."""
    return "\n".join(l for l in lines if l.split()[2:3] in (["D"], ["B"], ["X"], ["K"]) or l.startswith("SLIP ")) + "\n"


def write_digest(path, route, lines, end):
    schedule = base64.b64encode(zlib.compress(dvd_schedule(lines).encode(), 9)).decode()
    with open(path, "w", newline="\n") as f:
        f.write("# Parity digest (tools/parity_check.py): when the original's disc reads ended, and hashes of its\n"
                "# parity trace's segments in Dolphin. No game data.\n")
        f.write("format %d\nroute %s\nend %d\n" % (FORMAT, route, end))
        for i in range(0, len(schedule), 100):
            f.write("dvd %s\n" % schedule[i:i + 100])
        for marker, update, count, h in segment_hashes(lines):
            f.write("seg %d %d %s %s\n" % (update, count, h, marker.replace(" ", "|")))


def read_digest(path):
    d = dict(dvd="", segs=[])
    for line in open(path):
        if line.startswith("#") or not line.strip():
            continue
        key, _, rest = line.rstrip("\n").partition(" ")
        if key == "dvd":
            d["dvd"] += rest
        elif key == "seg":
            update, count, h, marker = rest.split(" ", 3)
            d["segs"].append((marker.replace("|", " "), int(update), int(count), h))
        else:
            d[key] = rest
    d["schedule"] = zlib.decompress(base64.b64decode(d["dvd"])).decode()
    return d


def read_expected(path=EXPECTED):
    """route -> {"shifts": {segment: shift}, "first": (segment, update) or None}: expected.txt's lines

      ROUTE shift SEGMENT +N     the segment's marker comes N updates later on the port (by design)
      ROUTE first SEGMENT UPDATE the first difference, no sooner than this (the cause in the comment)
    """
    out = collections.defaultdict(lambda: dict(shifts={}, first=None))
    if os.path.exists(path):
        for number, line in enumerate(open(path), 1):
            words = line.split("#")[0].split()
            if not words:
                continue
            if len(words) != 4 or words[1] not in ("shift", "first"):
                sys.exit("%s:%d: not ROUTE shift SEGMENT +N or ROUTE first SEGMENT UPDATE" % (path, number))
            route, what, segment, value = words[0], words[1], int(words[2]), int(words[3])
            if what == "shift":
                out[route]["shifts"][segment] = value
            else:
                out[route]["first"] = (segment, value)
    return out


def unexpected(report, expected):
    """What in a comparison's report expected.txt doesn't allow: a shift before the first difference
    that isn't listed, or a first difference sooner than listed."""
    first = report["first_divergence"]
    first_at = (first["segment"], first.get("update_a", 0)) if first else None
    allowed = expected["first"]
    if first_at is not None and allowed is not None and report.get("digest"):
        allowed = (allowed[0], 0)  # a digest tells only the segment
    new = []
    for x in report["shifts"]:
        if first_at is not None and x["segment"] >= first_at[0]:
            break
        if expected["shifts"].get(x["segment"]) != x["shift"]:
            new.append("segment %d (%s) shifted %+d updates" % (x["segment"], x["marker"], x["shift"]))
    if first_at is not None and (allowed is None or first_at < allowed):
        new.append("segment %d differs at update %d: %s" % (first_at[0], first_at[1], first.get("detail", first.get("reason"))))
    return new


# import

def cmd_import(args):
    os.makedirs(DIGESTS, exist_ok=True)
    if args.ref:
        os.makedirs(args.ref, exist_ok=True)
    status = 0
    for route in args.routes:
        script = script_path(args, route)
        runs = [os.path.join(args.logs, "%s_%s.log" % (route, t)) for t in ("a", "b")]
        missing = [r for r in runs if not os.path.exists(r)]
        if missing:
            print("%s: no log %s" % (route, ", ".join(missing)))
            status = 1
            continue
        a, b = (pt_lines(r) for r in runs)
        # Dolphin is stopped a little after the script's end, at no fixed update: compare the common part.
        end = min(last_update(a), last_update(b), script_end(script) + 60) - 1
        a, b = trim(a, end), trim(b, end)
        if a != b:
            first = next(i for i in range(min(len(a), len(b))) if a[i] != b[i]) if a[:len(b)] != b[:len(a)] else None
            print("%s: the two Dolphin runs differ%s" % (
                route, " at line %d:\n  a: %s\n  b: %s" % (first + 1, a[first], b[first]) if first is not None
                else " in length (%d, %d lines)" % (len(a), len(b))))
            status = 1
            continue
        if not any(l.split()[2:3] == ["S"] for l in a):
            print("%s: no state records in the log" % route)
            status = 1
            continue
        if args.ref:
            with open(os.path.join(args.ref, route + ".txt"), "w", newline="\n") as f:
                f.write("\n".join(a) + "\n")
        write_digest(os.path.join(DIGESTS, route + ".txt"), route, a, end)
        slips = sum(1 for l in a if l.startswith("SLIP"))
        reads = sum(1 for l in a if l.split()[2:3] == ["D"])
        print("%s: both runs the same, %d lines to update %d (%d disc reads, %d SLIP)" % (route, len(a), end, reads,
                                                                                         slips))
    return status


# check

def run_route(args, route, run, schedule_path, frames):
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(run)
    if args.template:
        shutil.copytree(args.template, os.path.join(run, "user"))
    else:
        os.makedirs(os.path.join(run, "user"))
    level = ROUTES[route][1]
    shutil.copy(script_path(args, route), os.path.join(run, "route.txt"))
    shutil.copy(schedule_path, os.path.join(run, "schedule.txt"))
    run_win = windows_path(run)
    cmd = [args.exe, "--headless", "--lockstep", *PINNED_MOUSE, "--user", run_win + "\\user", "--exit-after", str(frames),
           "--input-script", run_win + "\\route.txt", "--trace", run_win + "\\trace.txt",
           "--dvd-schedule", run_win + "\\schedule.txt"]
    if level:
        cmd += ["--route-level", level]
    cmd.append(args.disc)
    start = time.monotonic()
    # Long routes (full playthroughs) get longer: the port plays about 50 updates a second.
    timeout = max(args.timeout, frames / 25.0)
    result = dict(route=route)
    lines = []
    stalled_at = None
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
            if (stalled_at is not None and elapsed - stalled_at > 10) or elapsed > timeout:
                kill_leftovers(run_win)
                result["killed"] = "hang" if stalled_at is not None else "timeout"
                proc.wait(30)
                break
        reader.join(5)
    result["wall_s"] = round(time.monotonic() - start, 1)
    result["crash"] = next((l.strip() for l in lines if CRASH.match(l.strip())), None)
    return result


def check_route(args, route, expected):
    digest_path = os.path.join(DIGESTS, route + ".txt")
    ref_path = os.path.join(args.ref, route + ".txt") if args.ref else None
    have_ref = ref_path is not None and os.path.exists(ref_path)
    if not have_ref and not os.path.exists(digest_path):
        return route, "no reference (%s) and no digest (%s)" % (ref_path, digest_path), [], False
    run = os.path.join(args.runs, route)
    os.makedirs(run, exist_ok=True)
    script = script_path(args, route)
    end = script_end(script) + 59
    if have_ref:
        ref = pt_lines(ref_path)
        schedule = ref_path
    else:
        digest = read_digest(digest_path)
        schedule = os.path.join(args.runs, route + ".schedule.txt")  # beside the run, which starts empty
        with open(schedule, "w", newline="\n") as f:
            f.write(digest["schedule"])
        end = int(digest["end"])
    if have_ref:
        end = min(end, last_update(ref))
    # Frames shown are pad updates plus loading screens' frames: enough to pass the end, then trim.
    r = run_route(args, route, run, schedule, end + 2500)
    problem = r.get("crash") or r.get("killed")
    if problem:
        return route, "%s (%.0f s)" % (problem, r["wall_s"]), [problem], False
    port = pt_lines(os.path.join(run, "trace.txt"))
    if last_update(port) < end:
        end = last_update(port) - 1
    port = trim(port, end)
    if have_ref:
        ref = trim(ref, end)
        ra, sa = parse_lines(ref)
        rb, sb = parse_lines(port)
        report, lines = trace_compare.compare_records(ra, rb, sa, sb, args.tol, args.tol_default, 3, "original",
                                                      "port")
        with open(os.path.join(run, "compare.txt"), "w") as f:
            f.write("\n".join(lines) + "\n")
        new = unexpected(report, expected[route])
        drift = report["first_float_drift"]
        first = report["first_divergence"]
        text = "%s%s%s" % (
            "first difference in segment %d at update %s" % (first["segment"], first.get("update_a"))
            if first else "equal to the end (update %d)" % end,
            "; floats first differ at update %s (%s.%s)" % (drift["update_a"], drift["kind"], drift["field"])
            if drift else "; floats exact",
            "; shifted: " + ", ".join("segment %d %+d" % (s["segment"], s["shift"]) for s in report["shifts"])
            if report["shifts"] else "")
    else:
        # Only whole segments can be told apart: a segment differs, or it doesn't. One whose own marker or
        # the next is shifted by other than whole trace periods isn't compared (its records fall elsewhere:
        # that needs --ref), nor the last one when the port stopped before the digest's end.
        theirs = digest["segs"]
        ours = segment_hashes(port)
        whole = end == int(digest["end"]) and len(ours) == len(theirs)
        report = dict(shifts=[], first_divergence=None, digest=True)
        for i, (marker, update, count, h) in enumerate(theirs):
            last = i == len(theirs) - 1
            if i >= len(ours) or (last and not whole):
                break
            m2, u2, c2, h2 = ours[i]
            if m2 != marker:
                report["first_divergence"] = dict(segment=i, update_a=update, detail="marker %s, port %s" % (marker, m2))
                break
            if u2 != update:
                report["shifts"].append(dict(segment=i, marker=marker, shift=u2 - update))
            if last:
                same_end = u2 == update  # both cut at the same update
            elif i + 1 < len(ours):
                next_shift = ours[i + 1][1] - theirs[i + 1][1]
                same_end = next_shift == u2 - update
                if not same_end and expected[route]["shifts"].get(i + 1, 0) != next_shift:
                    # The segment ended elsewhere: something in it went differently.
                    report["first_divergence"] = dict(
                        segment=i, update_a=update, detail="ends %+d updates off (digest only: give --ref)" % next_shift)
                    break
            else:
                break
            if (c2, h2) != (count, h) and (u2 - update) % 30 == 0 and same_end:
                report["first_divergence"] = dict(segment=i, update_a=update, detail="differs (digest only: give --ref)")
                break
        new = unexpected(report, expected[route])
        first = report["first_divergence"]
        text = ("first difference in segment %d (digest)" % first["segment"] if first
                else "segments equal (digest)")
    text += " (%.0f s)" % r["wall_s"]
    return route, text, new, True


def cmd_check(args):
    for need in ("exe", "disc", "runs"):
        if getattr(args, need) is None:
            sys.exit("check needs --%s" % need)
    args.exe = os.path.abspath(args.exe)
    args.runs = os.path.abspath(args.runs)
    os.makedirs(args.runs, exist_ok=True)
    expected = read_expected()
    start = time.monotonic()
    failed = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(args.jobs, 4))) as pool:
        for route, text, new, ran in pool.map(lambda r: check_route(args, r, expected), args.routes):
            print("%s: %s" % (route, text), flush=True)
            for n in new:
                print("  NEW: %s" % n, flush=True)
            if new or not ran:
                failed.append(route)
    print("\n%d of %d routes as expected in %.0f s" % (len(args.routes) - len(failed), len(args.routes),
                                                       time.monotonic() - start))
    pipeline_seed.report_missing(args.runs)
    return 1 if failed else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("action", choices=("import", "check", "list"))
    ap.add_argument("--routes", default=",".join(ROUTES), help="comma-separated (default: all)")
    ap.add_argument("--decomp", default=DECOMP, help="the decomp, for the route scripts (default extern/decomp)")
    ap.add_argument("--ref", help="folder of reference traces (REF/ROUTE.txt), WSL path")
    ap.add_argument("--logs", help="import: folder of Dolphin's logs ROUTE_a.log and ROUTE_b.log")
    ap.add_argument("--exe", help="check: moh_frontline.exe, a WSL path on a Windows drive")
    ap.add_argument("--disc", help="check: the disc image, as a Windows path")
    ap.add_argument("--runs", help="check: folder for the runs, on a Windows drive (WSL path)")
    ap.add_argument("--template", help="check: user folder to copy into each run (WSL path)")
    ap.add_argument("--jobs", type=int, default=3, help="check: games at once (at most 4)")
    ap.add_argument("--timeout", type=float, default=600, help="check: seconds before a run is ended")
    ap.add_argument("--tol", action="append", default=[], metavar="FIELD=EPS",
                    help="check: tolerance for a float field, absolute (default: exact)")
    ap.add_argument("--tol-default", type=float, default=0.0, help="check: tolerance for other floats")
    args = ap.parse_args()
    args.routes = [r.strip() for r in args.routes.split(",") if r.strip()]
    for r in args.routes:
        if r not in ROUTES:
            ap.error("not a route: %s (see list)" % r)
    tol = {}
    for t in args.tol:
        key, _, value = t.partition("=")
        tol[key] = float(value)
    args.tol = tol
    if args.action == "list":
        for name, (script, level) in ROUTES.items():
            print("%-16s %-42s %s" % (name, script, "--route-level " + level if level else ""))
        return 0
    if args.action == "import":
        if not args.logs:
            ap.error("import needs --logs")
        return cmd_import(args)
    return cmd_check(args)


if __name__ == "__main__":
    sys.exit(main())
