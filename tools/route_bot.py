#!/usr/bin/env python3
"""Full-level routes made by the port's bot (pc/parity/bot.cpp), for the parity set (tests/parity/full).

    python3 tools/route_bot.py make --level 2_1 --exe /mnt/c/.../moh_frontline.exe --disc 'C:\\...\\disc.iso' \\
        --runs /mnt/c/.../bot-runs [--plan FILE] [--template USER] [--name NAME] [--updates N] [--schedule TRACE]
        [--go-on ROUTE --from UPDATE] [--schedule-until UPDATE] [--dump-every N] [--extra OPTIONS]
        The bot plays the level from its start (the boot and menus of the level's decomp route, then the bot) in
        lockstep and writes the route it played: RUNS/NAME/route.txt, its log route.txt.log and the trace.
        It ends when the level is complete (exit 0), or the bot gives up (exit 1: where and why in the log).
        --schedule: the original's trace to load as long as (--dvd-schedule), so the level starts at the update it
        does in Dolphin: the level's parity reference (dolphin-parity/ref/route_LEVEL.txt), or a Dolphin log of an
        earlier bot route. --go-on: play a route made before until UPDATE, the bot from there (with the Dolphin log
        of that route as the schedule, to go on from where Dolphin and the port still agree). The schedule is kept
        only to where the bot takes over (--from with --go-on, else the menus' end); --schedule-until UPDATE
        overrides that: a route made before goes on as it was made only with the schedule it was made with (the
        level's reference and a bot route from the level's start: the update its bot took over, 2938 for most
        levels; a route made before the cut existed: a large number, no cut).
        Plans used for the parity set are in tests/parity/full/plans.

    python3 tools/route_bot.py replay --level 2_1 --exe ... --disc ... --runs ... [--name NAME] [--dolphin LOG]
        Plays RUNS/NAME/route.txt without the bot and compares the trace with the bot's run: the route must
        replay exactly, or the bot changed game state while it read it.
        --dolphin: the route's own Dolphin log (from `dolphin`): the replay loads on that log's schedule and its
        trace is compared with that log (disc reads left out, as parity_check.py does). This is the comparison
        with the original: the bot's run loads on its --schedule, the log of the route it started from, whose
        disc reads end at that route's times once the two part (make refuses a schedule whose pad differs before
        --from), and at once after it.

    python3 tools/route_bot.py dolphin --level 2_1 --runs ... --decomp DECOMP --work WORK --tag TAG [--name NAME]
        Builds the original with the route (the decomp's input_script.py and add_probes.py, as for the parity
        routes) and runs it in Dolphin to the route's end (dolphin_boot.py run --until), the log WORK/TAG.log.
        Only one Dolphin at a time: it waits while any Dolphin.exe is running.

    python3 tools/route_bot.py adopt --level 2_1 --runs ... [--name NAME]
        Copies the route into the parity set, tests/parity/full/full_LEVEL.txt (parity_check.py's full_LEVEL).

A route is the decomp's input script format: the menus as the level's parity route has them, then a `pad` line per
change of the pad (input_script.py), so it plays the same in the port (--input-script) and in Dolphin.
"""
import argparse
import bisect
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trace_compare  # noqa: E402
from level_smoke import windows_path, kill_leftovers  # noqa: E402
from parity_check import pt_lines, parse_lines, last_update, script_end  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FULL = os.path.join(ROOT, "tests", "parity", "full")
PREFIX_LINES = 20  # a parity route's boot and menus: through the last A press (the next line is `at 3300`)


def decomp_script(level):
    """The decomp route a level's boot and menus come from, and the --route-level and level probe."""
    if level == "6_1":  # a new game's first level
        return "research/probes/scripts/m1_opening.txt", None, None
    if level == "1_3":
        return "research/movies/route_carry_1_3.txt", "1_3_carry", "research/probes/levels/level_1_3_carry.cpp"
    if level.endswith("_carry"):
        # M_S_carry: level M_S with M_(S-1) won before it (health and ammunition carried, as in the campaign), the
        # boot and menus of route_M_S and this repo's probe (tests/parity/probes/level_carry.cpp, with defines).
        return "research/movies/route_%s.txt" % level[:-len("_carry")], level, "@level_carry.cpp"
    return "research/movies/route_%s.txt" % level, level, "research/probes/levels/level_%s.cpp" % level


def prefix(decomp, level):
    lines = open(os.path.join(decomp, decomp_script(level)[0])).read().splitlines()
    return "\n".join(lines[:PREFIX_LINES]) + "\n"


def truncate(text, until):
    """A bot route's text with its pad lines cut at update `until` (the boot and menus kept as they are)."""
    out, cursor, in_pads = [], 0, False
    for line in text.splitlines():
        words = line.split("#")[0].split()
        if words[:1] == ["at"] and not in_pads and len(out) >= PREFIX_LINES:
            in_pads = True
            cursor = int(words[1])
            out.append(line)
            continue
        if in_pads and words[:1] == ["pad"]:
            n = int(words[1])
            if cursor >= until:
                break
            if cursor + n > until:
                words[1] = str(until - cursor)
                line = " ".join(words)
                n = until - cursor
            cursor += n
        out.append(line)
    return "\n".join(out) + "\n"


def run_game(cmd, run, timeout):
    start = time.monotonic()
    with open(os.path.join(run, "out.txt"), "w") as out:
        proc = subprocess.Popen(cmd, cwd=run, stdout=out, stderr=subprocess.STDOUT)
        try:
            code = proc.wait(timeout)
        except subprocess.TimeoutExpired:
            kill_leftovers(windows_path(run))
            proc.wait(30)
            code = "timeout"
    return code, time.monotonic() - start


def user_folder(args, run):
    if args.template:
        shutil.copytree(args.template, os.path.join(run, "user"))
    else:
        os.makedirs(os.path.join(run, "user"))


def truncate_schedule(source, dest, until):
    """The schedule's lines (D, X, SLIP: those --dvd-schedule reads) before update UNTIL; the rest as they are."""
    with open(source, errors="replace") as f, open(dest, "w", newline="\n") as out:
        for line in f:
            at = line.find("PT ")
            slip = line.find("SLIP ")
            words = line[at:].split() if at >= 0 else line[slip:].split() if slip >= 0 else []
            if len(words) >= 2 and words[1].isdigit() and int(words[1]) >= until:
                continue
            out.write(line)


def schedule_parts(decomp, route, schedule, until):
    """The first update before UNTIL at which SCHEDULE (a Dolphin trace) shows another pad than ROUTE sets, or None.

    A schedule is only right for the route it was recorded with: once the inputs part, its disc reads end at that
    route's times (a pause that one route has and the other hasn't moves every stream read after it), and the
    port waits for them there, up to 10 s for a read the game blocks on."""
    sys.path.insert(0, os.path.join(decomp, "research", "tools"))
    import input_script
    try:
        steps, _ = input_script.parse(open(route).read())
    except SystemExit:
        return None  # an older input_script.py, without `pad` lines: not checked
    starts = [st[0] for st in steps]
    with open(schedule, errors="replace") as f:
        for line in f:
            at = line.find("PT ")
            words = line[at:].split() if at >= 0 else []
            if len(words) < 7 or words[2] != "S":
                continue
            update = int(words[1])
            if update >= until:
                break
            st = steps[max(0, bisect.bisect_right(starts, update) - 1)]
            want = ["pad=0x%04x" % st[1], "stick=%d,%d" % (st[2], st[3]), "cstick=%d,%d" % (st[4], st[5])]
            if words[3:6] != want:
                return update
    return None


def cmd_make(args):
    run = os.path.join(args.runs, args.name)
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(run)
    user_folder(args, run)
    with open(os.path.join(run, "prefix.txt"), "w", newline="\n") as f:
        f.write(prefix(args.decomp, args.level))
    w = windows_path(run)
    script = "prefix.txt"
    cmd = [args.exe, "--headless", "--lockstep", "--user", w + "\\user", "--trace", w + "\\trace.txt", "--bot",
           w + "\\route.txt", "--exit-after", str(args.updates), "--bot-prefix", w + "\\prefix.txt"]
    if args.go_on:
        # Go on from a route made before: it plays until --from, the bot from there.
        shutil.copy(args.go_on, os.path.join(run, "before.txt"))
        script = "before.txt"
        cmd += ["--bot-from", str(args.go_from)]
    cmd += ["--input-script", w + "\\" + script]
    if args.schedule:
        # The original's trace of this route (or of its boot and menus): the port loads as long as Dolphin did,
        # so the level starts at the same update and the route plays the same there.
        # Only to where the bot takes over: after that the reads and long frames are the other route's (its own
        # sound banks, at other times), and would hold the bot's reads for no reason. Its reads then take no time,
        # in the replay too, which reads this copy.
        until = args.schedule_until if args.schedule_until is not None else args.go_from if args.go_on else \
            script_end(os.path.join(run, "prefix.txt"))
        parts = schedule_parts(args.decomp, os.path.join(run, script), args.schedule, until)
        if parts is not None:
            # A 6_2_carry route was made on route_6_2's reference, which parts from it at 2940: the bot's pause
            # for the cheat moved the streams' reads 116 updates there, the port waited 10 s for a read at 5378,
            # and the run left Dolphin's (3 rand draws fewer by 5400).
            sys.exit("%s: --schedule %s is another route's from update %d (its pad differs), before --from %d: give "
                     "the Dolphin log of the route played until then (route_bot.py dolphin)" % (
                         args.name, args.schedule, parts, until))
        truncate_schedule(args.schedule, os.path.join(run, "schedule.txt"), until)
        cmd += ["--dvd-schedule", w + "\\schedule.txt"]
    if args.plan:
        shutil.copy(args.plan, os.path.join(run, "plan.txt"))
        cmd += ["--bot-plan", w + "\\plan.txt"]
    level = decomp_script(args.level)[1]
    if level:
        cmd += ["--route-level", level]
    if args.dump_every:
        # Pictures to see what the bot did: RUNS/NAME/frames, every N updates.
        os.makedirs(os.path.join(run, "frames"), exist_ok=True)
        cmd += ["--dump-frames", w + "\\frames", "--dump-every", str(args.dump_every)]
    if args.extra:
        cmd += args.extra.split()
    cmd.append(args.disc)
    code, secs = run_game(cmd, run, args.updates / 20.0)
    log = open(os.path.join(run, "route.txt.log")).read().splitlines() if os.path.exists(
        os.path.join(run, "route.txt.log")) else []
    # The game also exits 0 at --exit-after: the level is complete only if the bot said so.
    complete = any("the level is ending" in l and "complete 1" in l for l in log)
    print("%s: %s (exit %s in %.0f s); %s" % (args.name, "level complete" if complete else "not complete", code, secs,
                                              log[-1] if log else "no bot log"))
    return 0 if complete else 1


def cmd_replay(args):
    made = os.path.join(args.runs, args.name)
    run = os.path.join(args.runs, args.name + "-replay")
    shutil.rmtree(run, ignore_errors=True)
    os.makedirs(run)
    user_folder(args, run)
    shutil.copy(os.path.join(made, "route.txt"), os.path.join(run, "route.txt"))
    end = script_end(os.path.join(run, "route.txt"))
    w = windows_path(run)
    cmd = [args.exe, "--headless", "--lockstep", "--user", w + "\\user", "--input-script", w + "\\route.txt",
           "--trace", w + "\\trace.txt", "--exit-after", str(end + 2500)]
    if args.dolphin:
        # The route's own run in Dolphin: its disc reads end, and its frames last, as they did there.
        shutil.copy(args.dolphin, os.path.join(run, "schedule.txt"))
        cmd += ["--dvd-schedule", w + "\\schedule.txt"]
    elif os.path.exists(os.path.join(made, "schedule.txt")):
        # Loaded as long as the bot's run was.
        shutil.copy(os.path.join(made, "schedule.txt"), os.path.join(run, "schedule.txt"))
        cmd += ["--dvd-schedule", w + "\\schedule.txt"]
    level = decomp_script(args.level)[1]
    if level:
        cmd += ["--route-level", level]
    cmd.append(args.disc)
    code, secs = run_game(cmd, run, (end + 2500) / 20.0)
    a = pt_lines(args.dolphin if args.dolphin else os.path.join(made, "trace.txt"))
    b = pt_lines(os.path.join(run, "trace.txt"))
    last = min(last_update(a), last_update(b), end) - 1
    a = [l for l in a if l.startswith("SLIP") or int(l.split()[1]) <= last]
    b = [l for l in b if l.startswith("SLIP") or int(l.split()[1]) <= last]
    ra, sa = parse_lines(a)
    rb, sb = parse_lines(b)
    report, lines = trace_compare.compare_records(ra, rb, sa, sb, {}, 0.0, 3, "dolphin" if args.dolphin else "bot",
                                                  "replay")
    with open(os.path.join(run, "compare.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")
    first = report["first_divergence"]
    print("%s: replay (exit %s, %.0f s) %s" % (args.name, code, secs, "first differs at update %s (%s)" % (
        first.get("update_a"), os.path.join(run, "compare.txt")) if first else "equal to update %d" % last))
    return 1 if first else 0


def dolphin_running():
    out = subprocess.run(["powershell.exe", "-NoProfile", "-Command",
                          "(Get-Process Dolphin -ErrorAction SilentlyContinue | Measure-Object).Count"],
                         capture_output=True, text=True).stdout.strip()
    return out not in ("", "0")


def cmd_dolphin(args):
    made = os.path.join(args.runs, args.name)
    route = os.path.join(made, "route.txt") if not args.route else args.route
    build = os.path.join(args.decomp, "build", "parity", "bot")
    os.makedirs(build, exist_ok=True)
    cpp = os.path.join(build, args.tag + ".cpp")
    elf = os.path.join(build, args.tag + ".elf")
    tools = os.path.join(args.decomp, "research", "tools")
    subprocess.run([sys.executable, os.path.join(tools, "input_script.py"), route, cpp], check=True, cwd=args.decomp)
    probes = [cpp, "research/probes/clock_probe.cpp", "research/probes/arena_probe.cpp"]
    probe = decomp_script(args.level)[2]
    defines = []
    if probe and probe.startswith("@"):
        probe = os.path.join(ROOT, "tests", "parity", "probes", probe[1:])
        mission, stage = args.level.split("_")[:2]
        defines = ["--define", "CARRY_MISSION=" + mission, "--define", "CARRY_STAGE=" + stage]
    if probe:
        probes.append(probe)
    probes.append("research/probes/parity_trace.cpp")
    subprocess.run([sys.executable, os.path.join(tools, "add_probes.py")] + probes + ["--output", elf] + defines,
                   check=True, cwd=args.decomp)
    while dolphin_running():
        print("a Dolphin is running: waiting", flush=True)
        time.sleep(60)
    until = script_end(route) + args.after
    secs = max(600, until // 5)
    subprocess.run([sys.executable, os.path.join(tools, "dolphin_boot.py"), "run", "--work", args.work, elf, "--secs",
                    str(secs), "--until", str(until), "--tag", args.tag], check=True, cwd=args.decomp)
    log = os.path.join(args.work, args.tag + ".log")
    lines = pt_lines(log)
    print("%s: Dolphin's trace to update %d of %d" % (args.tag, last_update(lines), until))
    return 0


def cmd_adopt(args):
    os.makedirs(FULL, exist_ok=True)
    out = os.path.join(FULL, "full_%s.txt" % args.level)
    shutil.copy(os.path.join(args.runs, args.name, "route.txt"), out)
    print("%s: %s" % (args.name, out))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("action", choices=("make", "replay", "dolphin", "adopt"))
    ap.add_argument("--level", required=True, help="MISSION_STAGE, 1_1 to 6_2, or MISSION_STAGE_carry: with the "
                    "level before won, its health and ammunition carried (stage 2 on)")
    ap.add_argument("--name", help="the run's folder name (default bot_LEVEL)")
    ap.add_argument("--exe")
    ap.add_argument("--disc")
    ap.add_argument("--runs", required=True, help="folder of the runs, on a Windows drive (WSL path)")
    ap.add_argument("--template", help="user folder to copy into each run (WSL path)")
    ap.add_argument("--plan", help="make: the bot's plan (pc/parity/bot.cpp)")
    ap.add_argument("--updates", type=int, default=150000, help="make: stop after this many frames")
    ap.add_argument("--schedule", help="make: the original's trace to load as long as (--dvd-schedule): the "
                    "level's parity reference (dolphin-parity/ref/route_LEVEL.txt) or a Dolphin log of the route")
    ap.add_argument("--schedule-until", type=int, help="make: keep the --schedule's reads before this update "
                    "(default: where the bot takes over)")
    ap.add_argument("--dump-every", type=int, help="make: write a frame every N updates to RUNS/NAME/frames")
    ap.add_argument("--extra", help="make: more options for the game, as one string (pictures: "
                    "--dump-every)")
    ap.add_argument("--go-on", help="make: a route made before, played until --from, then the bot")
    ap.add_argument("--from", dest="go_from", type=int, help="make: with --go-on, the update the bot takes over")
    ap.add_argument("--decomp", default=os.path.join(ROOT, "extern", "decomp"), help="the decomp (parity-trace)")
    ap.add_argument("--work", help="dolphin: dolphin_boot.py's work folder (Windows drive, WSL path)")
    ap.add_argument("--tag", help="dolphin: the log's name")
    ap.add_argument("--route", help="dolphin: a route file instead of the run's")
    ap.add_argument("--dolphin", help="replay: the route's Dolphin log, as the schedule and to compare with")
    ap.add_argument("--after", type=int, default=300, help="dolphin: updates to run past the route's end")
    args = ap.parse_args()
    args.name = args.name or "bot_" + args.level
    return dict(make=cmd_make, replay=cmd_replay, dolphin=cmd_dolphin, adopt=cmd_adopt)[args.action](args)


if __name__ == "__main__":
    sys.exit(main())
